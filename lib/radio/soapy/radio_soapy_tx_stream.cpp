// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_soapy_tx_stream.h"
#include "ocudu/adt/static_vector.h"
#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/ocuduvec/copy.h"
#include "ocudu/ocuduvec/zero.h"
#include "ocudu/radio/radio_constants.h"
#include <SoapySDR/Constants.h>
#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.h>
#include <SoapySDR/Time.hpp>
#include <algorithm>
#include <chrono>
#include <thread>

using namespace ocudu;

/// Timeout of a write call in microseconds.
static constexpr long WRITE_TIMEOUT_US = 10000;
/// Period of the status polling.
static constexpr std::chrono::microseconds STATUS_POLL_PERIOD{1000};

radio_soapy_tx_stream::radio_soapy_tx_stream(SoapySDR::Device&     device_,
                                             const configuration&  config,
                                             task_executor&        async_executor_,
                                             radio_event_notifier& notifier_) :
  device(device_),
  async_executor(async_executor_),
  notifier(notifier_),
  logger(ocudulog::fetch_basic_logger("RF", false)),
  stream_id(config.stream_id),
  srate_Hz(config.srate_Hz),
  nof_channels(config.channels.size()),
  packet_size(config.packet_size),
  pending(nof_channels, config.packet_size)
{
  if (!tx_handler.safe_execution([&]() {
        stream = device.setupStream(SOAPY_SDR_TX, SOAPY_SDR_CS16, config.channels, config.args);
        if (stream != nullptr) {
          buffer_size       = device.getStreamMTU(stream);
          has_hardware_time = device.hasHardwareTime();
        }
      })) {
    fmt::print("Error: failed to create the SoapySDR transmit stream. {}.\n", tx_handler.get_error_message());
  }
}

radio_soapy_tx_stream::~radio_soapy_tx_stream()
{
  if (stream != nullptr) {
    tx_handler.safe_execution([this]() { device.closeStream(stream); });
  }
}

bool radio_soapy_tx_stream::start()
{
  stop_control.reset();

  int status = 0;
  if (!tx_handler.safe_execution([&]() { status = device.activateStream(stream); })) {
    fmt::print("Error: failed to start the SoapySDR transmit stream. {}.\n", tx_handler.get_error_message());
    return false;
  }
  if (status != 0) {
    fmt::print("Error: failed to start the SoapySDR transmit stream. {}.\n", SoapySDR::errToStr(status));
    return false;
  }

  run_poll_status();
  return true;
}

void radio_soapy_tx_stream::stop()
{
  stop_control.stop();
  if (!tx_handler.safe_execution([this]() { device.deactivateStream(stream); })) {
    fmt::print("Error: failed to stop the SoapySDR transmit stream. {}.\n", tx_handler.get_error_message());
  }

  if (nof_transmissions != 0) {
    double us_per_sample = 1e6 / srate_Hz;
    logger.info("SoapySDR transmit stream {}: transmissions={} late={} avg_advance={:.0f}us min_advance={:.0f}us",
                stream_id,
                nof_transmissions,
                nof_late,
                static_cast<double>(sum_advance) / static_cast<double>(nof_transmissions) * us_per_sample,
                static_cast<double>(min_advance) * us_per_sample);
  }
}

void radio_soapy_tx_stream::notify(radio_event_type type, std::optional<baseband_gateway_timestamp> timestamp)
{
  notifier.on_radio_rt_event({.stream_id  = stream_id,
                              .channel_id = std::nullopt,
                              .source     = radio_event_source::TRANSMIT,
                              .type       = type,
                              .timestamp  = timestamp});
}

void radio_soapy_tx_stream::poll_status()
{
  size_t    channel_mask = 0;
  int       flags        = 0;
  long long time_ns      = 0;
  int       status       = SOAPY_SDR_TIMEOUT;
  if (!status_handler.safe_execution([&]() {
        status = device.readStreamStatus(stream, channel_mask, flags, time_ns, STATUS_POLL_PERIOD.count());
      })) {
    logger.warning("SoapySDR transmit stream {} status failed: {}", stream_id, status_handler.get_error_message());
    has_status = false;
    return;
  }

  if (status == SOAPY_SDR_NOT_SUPPORTED) {
    has_status = false;
    return;
  }

  // Some drivers report the same error without waiting once it occurs. Notify only status changes and keep the polling
  // period.
  if ((status == last_status) && (status != SOAPY_SDR_TIMEOUT)) {
    std::this_thread::sleep_for(STATUS_POLL_PERIOD);
    return;
  }
  last_status = status;

  std::optional<baseband_gateway_timestamp> timestamp;
  if ((flags & SOAPY_SDR_HAS_TIME) != 0) {
    timestamp = SoapySDR::timeNsToTicks(time_ns, srate_Hz);
  }

  switch (status) {
    case SOAPY_SDR_UNDERFLOW:
      notify(radio_event_type::UNDERFLOW, timestamp);
      break;
    case SOAPY_SDR_TIME_ERROR:
      notify(radio_event_type::LATE, timestamp);
      break;
    case SOAPY_SDR_TIMEOUT:
      break;
    default:
      if (status < 0) {
        notify(radio_event_type::OTHER, timestamp);
      }
      break;
  }
}

void radio_soapy_tx_stream::run_poll_status()
{
  auto token = stop_control.get_token();
  if (OCUDU_UNLIKELY(token.is_stop_requested()) || !has_status) {
    return;
  }

  // Skip the status reading in the first call, which runs in the thread that starts the radio.
  report_error_if_not(async_executor.defer([this, tk = std::move(token)]() {
    if (!tk.is_stop_requested()) {
      poll_status();
    }
    run_poll_status();
  }),
                      "Unable to run the SoapySDR stream status task");
}

void radio_soapy_tx_stream::check_deadline(baseband_gateway_timestamp ts)
{
  if (!has_hardware_time) {
    return;
  }

  long long now_ns = 0;
  if (!tx_handler.safe_execution([&]() { now_ns = device.getHardwareTime(); })) {
    logger.warning("SoapySDR device time is not available: {}", tx_handler.get_error_message());
    has_hardware_time = false;
    return;
  }

  int64_t advance = static_cast<int64_t>(ts) - SoapySDR::timeNsToTicks(now_ns, srate_Hz);
  ++nof_transmissions;
  sum_advance += advance;
  min_advance = std::min(min_advance, advance);
  if (advance <= 0) {
    ++nof_late;
    notify(radio_event_type::LATE, ts);
  }
}

bool radio_soapy_tx_stream::write_device(const baseband_gateway_buffer_reader& data,
                                         unsigned                              offset,
                                         unsigned                              nof_samples,
                                         baseband_gateway_timestamp            ts,
                                         bool                                  flush)
{
  while (nof_samples != 0) {
    static_vector<const void*, RADIO_MAX_NOF_CHANNELS> buffers;
    for (unsigned i_channel = 0; i_channel != nof_channels; ++i_channel) {
      buffers.push_back(data[i_channel].subspan(offset, nof_samples).data());
    }

    int flags = SOAPY_SDR_HAS_TIME;
    if (flush) {
      flags |= SOAPY_SDR_END_BURST;
    }

    int status = 0;
    if (!tx_handler.safe_execution([&]() {
          status = device.writeStream(stream,
                                      buffers.data(),
                                      nof_samples,
                                      flags,
                                      SoapySDR::ticksToTimeNs(static_cast<long long>(ts), srate_Hz),
                                      WRITE_TIMEOUT_US);
        })) {
      logger.error("SoapySDR transmit stream {} failed: {}", stream_id, tx_handler.get_error_message());
      notify(radio_event_type::OTHER, ts);
      return false;
    }

    if (status <= 0) {
      switch (status) {
        case SOAPY_SDR_TIME_ERROR:
          notify(radio_event_type::LATE, ts);
          break;
        case SOAPY_SDR_UNDERFLOW:
          notify(radio_event_type::UNDERFLOW, ts);
          break;
        default:
          logger.warning("SoapySDR transmit stream {} dropped {} samples: {}",
                         stream_id,
                         nof_samples,
                         SoapySDR::errToStr((status == 0) ? SOAPY_SDR_TIMEOUT : status));
          notify(radio_event_type::OTHER, ts);
          break;
      }
      return false;
    }

    auto nof_written = std::min(static_cast<unsigned>(status), nof_samples);
    offset += nof_written;
    nof_samples -= nof_written;
    ts += nof_written;
  }
  return true;
}

void radio_soapy_tx_stream::append_pending(const baseband_gateway_buffer_reader* data,
                                           unsigned                              offset,
                                           unsigned                              nof_samples)
{
  for (unsigned i_channel = 0; i_channel != nof_channels; ++i_channel) {
    span<ci16_t> destination = pending[i_channel].subspan(pending_count, nof_samples);
    if (data != nullptr) {
      ocuduvec::copy(destination, (*data)[i_channel].subspan(offset, nof_samples));
    } else {
      ocuduvec::zero(destination);
    }
  }
  pending_count += nof_samples;
}

unsigned radio_soapy_tx_stream::align_pending(baseband_gateway_timestamp ts, unsigned nof_samples)
{
  if (pending_count == 0) {
    pending_ts = ts;
    return 0;
  }

  const baseband_gateway_timestamp expected_ts = pending_ts + pending_count;

  // Skip the samples that overlap with the pending ones.
  if (ts < expected_ts) {
    return static_cast<unsigned>(std::min<uint64_t>(expected_ts - ts, nof_samples));
  }

  // Fill the gap with zeros. Complete and transmit the pending packet if the gap exceeds it.
  uint64_t gap = ts - expected_ts;
  if (gap < packet_size - pending_count) {
    append_pending(nullptr, 0, static_cast<unsigned>(gap));
    return 0;
  }
  append_pending(nullptr, 0, packet_size - pending_count);
  write_device(pending.get_reader(), 0, packet_size, pending_ts, true);
  pending_count = 0;
  pending_ts    = ts;
  return 0;
}

void radio_soapy_tx_stream::transmit(const baseband_gateway_buffer_reader&        data,
                                     const baseband_gateway_transmitter_metadata& metadata)
{
  ocudu_assert(data.get_nof_channels() == nof_channels, "Number of channels does not match.");

  auto token = stop_control.get_token();
  if (OCUDU_UNLIKELY(token.is_stop_requested())) {
    return;
  }

  const unsigned nof_samples = data.get_nof_samples();

  if (packet_size == 0) {
    check_deadline(metadata.ts);
    write_device(data, 0, nof_samples, metadata.ts, false);
    return;
  }

  unsigned offset = align_pending(metadata.ts, nof_samples);
  check_deadline(pending_ts);

  // Complete the pending packet.
  if (pending_count != 0) {
    unsigned nof_append = std::min(packet_size - pending_count, nof_samples - offset);
    append_pending(&data, offset, nof_append);
    offset += nof_append;
    if (pending_count != packet_size) {
      return;
    }
  }

  // Write complete packets. Request the transfer in the last write only.
  const unsigned nof_direct = ((nof_samples - offset) / packet_size) * packet_size;
  if (pending_count != 0) {
    write_device(pending.get_reader(), 0, packet_size, pending_ts, nof_direct == 0);
    pending_count = 0;
  }
  if (nof_direct != 0) {
    write_device(data, offset, nof_direct, metadata.ts + offset, true);
    offset += nof_direct;
  }

  // Keep the remainder for the next transmission.
  pending_ts = metadata.ts + offset;
  append_pending(&data, offset, nof_samples - offset);
}
