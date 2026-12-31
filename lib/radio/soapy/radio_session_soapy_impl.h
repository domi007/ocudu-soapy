// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "radio_soapy_baseband_gateway.h"
#include "radio_soapy_device_args.h"
#include "radio_soapy_exception_handler.h"
#include "ocudu/radio/capabilities/radio_rx_frequency_control.h"
#include "ocudu/radio/capabilities/radio_rx_gain_control.h"
#include "ocudu/radio/capabilities/radio_tx_frequency_control.h"
#include "ocudu/radio/capabilities/radio_tx_gain_control.h"
#include "ocudu/radio/radio_session.h"
#include <memory>

namespace ocudu {

/// Radio session based on a SoapySDR device.
class radio_session_soapy_impl : public radio_session,
                                 private radio_capabilities_registry,
                                 private radio_tx_gain_control,
                                 private radio_rx_gain_control,
                                 private radio_tx_frequency_control,
                                 private radio_rx_frequency_control
{
public:
  /// Opens and configures the device.
  radio_session_soapy_impl(const radio_configuration::radio& config,
                           task_executor&                    async_executor,
                           radio_event_notifier&             notifier);

  /// Returns true if the initialization is successful.
  bool is_successful() const { return init_successful; }

  // See interface for documentation.
  radio_capabilities_registry& get_capabilities_registry() override { return *this; }

  // See interface for documentation.
  baseband_gateway& get_baseband_gateway(unsigned stream_id) override;

  // See interface for documentation.
  baseband_gateway_timestamp read_current_time() override;

  // See interface for documentation.
  void start(baseband_gateway_timestamp init_time) override;

  // See interface for documentation.
  void stop() override;

private:
  /// Releases a SoapySDR device.
  struct device_deleter {
    void operator()(SoapySDR::Device* ptr) const;
  };

  // See the radio_capabilities_registry interface for documentation.
  void* query(radio_capability_key key) override;

  // See interface for documentation.
  bool set_tx_gain(unsigned port_id, double gain_dB) override;

  // See interface for documentation.
  bool set_rx_gain(unsigned port_id, double gain_dB) override;

  // See interface for documentation.
  bool set_tx_freq(unsigned stream_id, double center_freq_Hz) override;

  // See interface for documentation.
  bool set_rx_freq(unsigned stream_id, double center_freq_Hz) override;

  /// Selects the clock source.
  bool configure_clock(radio_configuration::clock_sources::source source);

  /// \brief Configures all the channels in a direction.
  /// \param[in] direction    SoapySDR direction.
  /// \param[in] stream       Stream configuration.
  /// \param[in] antenna      Antenna name. The driver selects it if empty.
  /// \param[in] bandwidth_Hz Analog filter bandwidth. It follows the sampling rate if absent.
  bool configure_channels(int                                direction,
                          const radio_configuration::stream& stream,
                          const std::string&                 antenna,
                          std::optional<double>              bandwidth_Hz);

  /// Configures the sampling rate of all the channels in a direction.
  bool configure_sampling_rate(int direction, unsigned nof_channels);

  /// Sets the gain of a channel if the device supports the value.
  bool set_gain(int direction, unsigned channel, double gain_dB);

  /// Sets the frequency of a channel if the device supports the value.
  bool set_frequency(int direction, unsigned channel, const radio_configuration::lo_frequency& freq);

  /// Runs a device call and prints an error if it fails.
  template <typename F>
  bool run(const char* description, F&& task);

  /// Set to true if the initialization is successful.
  bool init_successful = false;
  /// Sampling rate in Hz.
  const double srate_Hz;
  /// Number of transmit channels.
  unsigned nof_tx_channels = 0;
  /// Number of receive channels.
  unsigned nof_rx_channels = 0;
  /// SoapySDR device.
  std::unique_ptr<SoapySDR::Device, device_deleter> device;
  /// Baseband gateway. It is destroyed before the device.
  std::unique_ptr<radio_soapy_baseband_gateway> gateway;
};

} // namespace ocudu
