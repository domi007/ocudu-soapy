// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "radio_soapy_exception_handler.h"
#include "ocudu/gateways/baseband/baseband_gateway_transmitter.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_dynamic.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_reader.h"
#include "ocudu/ocudulog/logger.h"
#include "ocudu/radio/radio_event_notifier.h"
#include "ocudu/support/executors/task_executor.h"
#include "ocudu/support/synchronization/stop_event.h"
#include <SoapySDR/Device.hpp>
#include <vector>

namespace ocudu {

/// SoapySDR transmit stream for continuous transmission.
class radio_soapy_tx_stream : public baseband_gateway_transmitter
{
public:
  /// Transmit stream parameters.
  struct configuration {
    /// Stream identifier for notifications.
    unsigned stream_id;
    /// Sampling rate in Hz.
    double srate_Hz;
    /// Device channel indexes.
    std::vector<size_t> channels;
    /// SoapySDR stream arguments.
    SoapySDR::Kwargs args;
    /// \brief Transport packet size in samples per channel.
    ///
    /// The stream writes multiples of this size and requests their immediate transmission. The samples that do not
    /// complete a packet wait for the next transmission. Set to zero for writing the samples as they come.
    unsigned packet_size;
  };

  /// Creates the stream in the device.
  radio_soapy_tx_stream(SoapySDR::Device&     device_,
                        const configuration&  config,
                        task_executor&        async_executor_,
                        radio_event_notifier& notifier_);

  /// Releases the device stream.
  ~radio_soapy_tx_stream() override;

  /// Returns true if the stream creation is successful.
  bool is_successful() const { return stream != nullptr; }

  /// Returns the preferred number of samples per transmission.
  unsigned get_buffer_size() const { return buffer_size; }

  /// \brief Activates the stream.
  /// \return True if the activation is successful.
  bool start();

  /// Stops the transmission and deactivates the stream.
  void stop();

  // See interface for documentation.
  void transmit(const baseband_gateway_buffer_reader&        data,
                const baseband_gateway_transmitter_metadata& metadata) override;

private:
  /// \brief Writes samples in the device.
  /// \param[in] data        Samples to transmit.
  /// \param[in] offset      Index of the first sample.
  /// \param[in] nof_samples Number of samples.
  /// \param[in] ts          Transmission time of the first sample.
  /// \param[in] flush       Set to true for starting the transfer immediately.
  /// \return True if the device accepts all the samples.
  bool write_device(const baseband_gateway_buffer_reader& data,
                    unsigned                              offset,
                    unsigned                              nof_samples,
                    baseband_gateway_timestamp            ts,
                    bool                                  flush);

  /// Appends samples to the pending packet. It appends zeros if \c data is \c nullptr.
  void append_pending(const baseband_gateway_buffer_reader* data, unsigned offset, unsigned nof_samples);

  /// \brief Resolves a discontinuity between the pending samples and a new transmission.
  /// \return The number of samples to skip from the new transmission.
  unsigned align_pending(baseband_gateway_timestamp ts, unsigned nof_samples);

  /// Checks if the transmission is on time.
  void check_deadline(baseband_gateway_timestamp ts);

  /// Reads the stream status and notifies its events.
  void poll_status();

  /// Runs the status polling through the asynchronous task executor.
  void run_poll_status();

  /// Notifies a transmit event.
  void notify(radio_event_type type, std::optional<baseband_gateway_timestamp> timestamp);

  /// SoapySDR device.
  SoapySDR::Device& device;
  /// Asynchronous task executor.
  task_executor& async_executor;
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
  /// Transport packet size in samples per channel.
  const unsigned packet_size;
  /// Device stream.
  SoapySDR::Stream* stream = nullptr;
  /// Preferred number of samples per transmission.
  unsigned buffer_size = 0;
  /// Set to true if the device provides its time.
  bool has_hardware_time = false;
  /// Samples pending to complete a packet.
  baseband_gateway_buffer_dynamic pending;
  /// Number of pending samples.
  unsigned pending_count = 0;
  /// Transmission time of the first pending sample.
  baseband_gateway_timestamp pending_ts = 0;
  /// Last status that the device reported.
  int last_status = 0;
  /// Set to true if the device supports status polling.
  bool has_status = true;
  /// Exception handler for the transmission.
  radio_soapy_exception_handler tx_handler;
  /// Exception handler for the status polling.
  radio_soapy_exception_handler status_handler;
  /// Number of transmissions.
  uint64_t nof_transmissions = 0;
  /// Number of late transmissions.
  uint64_t nof_late = 0;
  /// Accumulated transmission advance in samples.
  int64_t sum_advance = 0;
  /// Minimum transmission advance in samples.
  int64_t min_advance = INT64_MAX;
  /// Stop control.
  rt_stop_event_source stop_control;
};

} // namespace ocudu
