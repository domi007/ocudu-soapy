// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "radio_soapy_exception_handler.h"
#include "ocudu/gateways/baseband/baseband_gateway_receiver.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_dynamic.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_writer.h"
#include "ocudu/ocudulog/logger.h"
#include "ocudu/radio/radio_event_notifier.h"
#include "ocudu/support/synchronization/stop_event.h"
#include <SoapySDR/Device.hpp>
#include <vector>

namespace ocudu {

/// \brief SoapySDR receive stream.
///
/// Delivers a contiguous sequence of samples that starts at the time given to start(). Zeros replace the samples that
/// the device loses.
class radio_soapy_rx_stream : public baseband_gateway_receiver, private radio_soapy_exception_handler
{
public:
  /// Receive stream parameters.
  struct configuration {
    /// Stream identifier for notifications.
    unsigned stream_id;
    /// Sampling rate in Hz.
    double srate_Hz;
    /// Device channel indexes.
    std::vector<size_t> channels;
    /// SoapySDR stream arguments.
    SoapySDR::Kwargs args;
  };

  /// Creates the stream in the device.
  radio_soapy_rx_stream(SoapySDR::Device& device_, const configuration& config, radio_event_notifier& notifier_);

  /// Releases the device stream.
  ~radio_soapy_rx_stream() override;

  /// Returns true if the stream creation is successful.
  bool is_successful() const { return stream != nullptr; }

  /// Returns the preferred number of samples per reception.
  unsigned get_buffer_size() const { return buffer_size; }

  /// \brief Activates the stream.
  /// \param[in] init_time Timestamp of the first delivered sample.
  /// \return True if the activation is successful.
  bool start(baseband_gateway_timestamp init_time);

  /// Stops the reception and deactivates the stream.
  void stop();

  // See interface for documentation.
  metadata receive(baseband_gateway_buffer_writer& data) override;

private:
  /// Result of reading from the device.
  enum class read_status { success, retry, failure };

  /// \brief Reads samples from the device into the staging buffer.
  /// \param[in] nof_samples Maximum number of samples to read.
  /// \param[in] expected_ts Timestamp of the next sample to deliver.
  read_status read_device(unsigned nof_samples, baseband_gateway_timestamp expected_ts);

  /// Notifies a receive event.
  void notify(radio_event_type type, baseband_gateway_timestamp timestamp);

  /// SoapySDR device.
  SoapySDR::Device& device;
  /// Radio event notifier.
  radio_event_notifier& notifier;
  /// Radio logger.
  ocudulog::basic_logger& logger;
  /// Stream identifier.
  const unsigned stream_id;
  /// Sampling rate in Hz.
  const double srate_Hz;
  /// Number of channels.
  const unsigned nof_channels;
  /// Device stream.
  SoapySDR::Stream* stream = nullptr;
  /// Preferred number of samples per reception.
  unsigned buffer_size = 0;
  /// Samples read from the device and pending to deliver.
  baseband_gateway_buffer_dynamic staging;
  /// Index of the first pending sample in the staging buffer.
  unsigned staging_offset = 0;
  /// Number of pending samples in the staging buffer.
  unsigned staging_count = 0;
  /// Timestamp of the first pending sample in the staging buffer.
  baseband_gateway_timestamp staging_ts = 0;
  /// Timestamp of the next sample to deliver.
  baseband_gateway_timestamp next_ts = 0;
  /// Set to true once the first sample is delivered.
  bool aligned = false;
  /// Set to true if the device reported an overflow whose lost samples are not accounted for.
  bool overflow_reported = false;
  /// Number of consecutive read timeouts.
  unsigned nof_timeouts = 0;
  /// Number of lost sample gaps.
  uint64_t nof_gaps = 0;
  /// Number of lost samples.
  uint64_t nof_lost_samples = 0;
  /// Stop control.
  rt_stop_event_source stop_control;
};

} // namespace ocudu
