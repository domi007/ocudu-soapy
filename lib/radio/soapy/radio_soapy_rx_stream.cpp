// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_soapy_rx_stream.h"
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

/// Timeout of a read call in microseconds.
static constexpr long READ_TIMEOUT_US = 200000;
/// Number of consecutive read timeouts that cause a failure.
static constexpr unsigned MAX_NOF_TIMEOUTS = 5;
/// Maximum duration of a reception in seconds. It bounds the latency of the received samples.
static constexpr double MAX_BUFFER_DURATION_S = 100e-6;

/// Sets all the samples from an offset to zero.
static void zero_tail(baseband_gateway_buffer_writer& data, unsigned offset, unsigned count)
{
  for (unsigned i_channel = 0, i_end = data.get_nof_channels(); i_channel != i_end; ++i_channel) {
    ocuduvec::zero(data[i_channel].subspan(offset, count));
  }
}

radio_soapy_rx_stream::radio_soapy_rx_stream(SoapySDR::Device&     device_,
                                             const configuration&  config,
                                             radio_event_notifier& notifier_) :
  device(device_),
  notifier(notifier_),
  logger(ocudulog::fetch_basic_logger("RF", false)),
  stream_id(config.stream_id),
  srate_Hz(config.srate_Hz),
  nof_channels(config.channels.size()),
  staging(nof_channels, 0)
{
  size_t mtu = 0;
  if (!safe_execution([&]() {
        stream = device.setupStream(SOAPY_SDR_RX, SOAPY_SDR_CS16, config.channels, config.args);
        mtu    = (stream != nullptr) ? device.getStreamMTU(stream) : 0;
      })) {
    fmt::print("Error: failed to create the SoapySDR receive stream. {}.\n", get_error_message());
    return;
  }

  buffer_size = std::max(1U, static_cast<unsigned>(srate_Hz * MAX_BUFFER_DURATION_S));
  if (mtu != 0) {
    buffer_size = std::min(buffer_size, static_cast<unsigned>(mtu));
  }
  staging.resize(buffer_size);
}

radio_soapy_rx_stream::~radio_soapy_rx_stream()
{
  if (stream != nullptr) {
    safe_execution([this]() { device.closeStream(stream); });
  }
}

bool radio_soapy_rx_stream::start(baseband_gateway_timestamp init_time)
{
  next_ts = init_time;
  stop_control.reset();

  int status = 0;
  if (!safe_execution([&]() { status = device.activateStream(stream); })) {
    fmt::print("Error: failed to start the SoapySDR receive stream. {}.\n", get_error_message());
    return false;
  }
  if (status != 0) {
    fmt::print("Error: failed to start the SoapySDR receive stream. {}.\n", SoapySDR::errToStr(status));
    return false;
  }
  return true;
}

void radio_soapy_rx_stream::stop()
{
  stop_control.stop();
  if (!safe_execution([this]() { device.deactivateStream(stream); })) {
    fmt::print("Error: failed to stop the SoapySDR receive stream. {}.\n", get_error_message());
  }
  logger.info("SoapySDR receive stream {}: gaps={} lost_samples={}", stream_id, nof_gaps, nof_lost_samples);
}

void radio_soapy_rx_stream::notify(radio_event_type type, baseband_gateway_timestamp timestamp)
{
  notifier.on_radio_rt_event({.stream_id  = stream_id,
                              .channel_id = std::nullopt,
                              .source     = radio_event_source::RECEIVE,
                              .type       = type,
                              .timestamp  = timestamp});
}

radio_soapy_rx_stream::read_status radio_soapy_rx_stream::read_device(unsigned                   nof_samples,
                                                                      baseband_gateway_timestamp expected_ts)
{
  static_vector<void*, RADIO_MAX_NOF_CHANNELS> buffers;
  for (unsigned i_channel = 0; i_channel != nof_channels; ++i_channel) {
    buffers.push_back(staging[i_channel].data());
  }

  int       status  = 0;
  int       flags   = 0;
  long long time_ns = 0;
  if (!safe_execution([&]() {
        status = device.readStream(
            stream, buffers.data(), std::min(nof_samples, buffer_size), flags, time_ns, READ_TIMEOUT_US);
      })) {
    logger.error("SoapySDR receive stream {} failed: {}", stream_id, get_error_message());
    return read_status::failure;
  }

  if ((status == 0) || (status == SOAPY_SDR_TIMEOUT)) {
    ++nof_timeouts;
    return (nof_timeouts < MAX_NOF_TIMEOUTS) ? read_status::retry : read_status::failure;
  }
  nof_timeouts = 0;

  if (status == SOAPY_SDR_OVERFLOW) {
    overflow_reported = true;
    notify(radio_event_type::OVERFLOW, expected_ts);
    return read_status::retry;
  }

  if (status < 0) {
    logger.error("SoapySDR receive stream {} failed: {}", stream_id, SoapySDR::errToStr(status));
    return read_status::failure;
  }

  staging_offset = 0;
  staging_count  = status;
  staging_ts     = expected_ts;
  if ((flags & SOAPY_SDR_HAS_TIME) != 0) {
    staging_ts = SoapySDR::timeNsToTicks(time_ns, srate_Hz);
  }

  // A timestamp in the future means that samples are missing.
  if (staging_ts > expected_ts) {
    if (!aligned) {
      logger.warning("SoapySDR receive stream {} started {} samples late", stream_id, staging_ts - expected_ts);
    } else {
      ++nof_gaps;
      nof_lost_samples += staging_ts - expected_ts;
      if (!overflow_reported) {
        notify(radio_event_type::OVERFLOW, expected_ts);
      }
    }
  }
  overflow_reported = false;

  return read_status::success;
}

baseband_gateway_receiver::metadata radio_soapy_rx_stream::receive(baseband_gateway_buffer_writer& data)
{
  ocudu_assert(data.get_nof_channels() == nof_channels, "Number of channels does not match.");

  const unsigned nof_samples = data.get_nof_samples();
  metadata       result      = {.ts = next_ts};

  auto token = stop_control.get_token();
  if (OCUDU_UNLIKELY(token.is_stop_requested())) {
    zero_tail(data, 0, nof_samples);
    return result;
  }

  // Bounds the number of samples to discard, in case the device timestamps go backwards.
  const uint64_t max_nof_discarded = static_cast<uint64_t>(srate_Hz) + nof_samples;
  uint64_t       nof_discarded     = 0;

  unsigned count = 0;
  while (count != nof_samples) {
    const baseband_gateway_timestamp current_ts = next_ts + count;
    const unsigned                   remaining  = nof_samples - count;

    if (staging_count == 0) {
      // Read in large blocks while discarding the samples prior to the start time.
      read_status status = read_device(aligned ? remaining : buffer_size, current_ts);
      if (status == read_status::retry) {
        continue;
      }
      if ((status == read_status::failure) || (nof_discarded > max_nof_discarded)) {
        // Keep the pace of the sampling rate, otherwise the baseband processing runs faster than real time.
        nof_timeouts  = 0;
        staging_count = 0;
        notify(radio_event_type::OTHER, current_ts);
        zero_tail(data, count, remaining);
        std::this_thread::sleep_for(std::chrono::duration<double>(remaining / srate_Hz));
        break;
      }
    }

    // Discard samples from the past.
    if (staging_ts < current_ts) {
      auto nof_drop = static_cast<unsigned>(std::min<uint64_t>(current_ts - staging_ts, staging_count));
      staging_offset += nof_drop;
      staging_count -= nof_drop;
      staging_ts += nof_drop;
      nof_discarded += nof_drop;
      continue;
    }

    // Replace missing samples with zeros.
    if (staging_ts > current_ts) {
      auto nof_zeros = static_cast<unsigned>(std::min<uint64_t>(staging_ts - current_ts, remaining));
      zero_tail(data, count, nof_zeros);
      count += nof_zeros;
      aligned = true;
      continue;
    }

    // Deliver samples.
    unsigned nof_copy = std::min(staging_count, remaining);
    for (unsigned i_channel = 0; i_channel != nof_channels; ++i_channel) {
      ocuduvec::copy(data[i_channel].subspan(count, nof_copy),
                     span<const ci16_t>(staging[i_channel]).subspan(staging_offset, nof_copy));
    }
    aligned = true;
    count += nof_copy;
    staging_offset += nof_copy;
    staging_count -= nof_copy;
    staging_ts += nof_copy;
  }

  next_ts += nof_samples;
  return result;
}
