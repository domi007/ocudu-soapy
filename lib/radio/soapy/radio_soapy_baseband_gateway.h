// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include "radio_soapy_rx_stream.h"
#include "radio_soapy_tx_stream.h"
#include "ocudu/gateways/baseband/baseband_gateway.h"

namespace ocudu {

/// Baseband gateway that comprises a SoapySDR transmit and receive stream.
class radio_soapy_baseband_gateway : public baseband_gateway
{
public:
  /// Creates the streams in the device.
  radio_soapy_baseband_gateway(SoapySDR::Device&                           device,
                               const radio_soapy_tx_stream::configuration& tx_config,
                               const radio_soapy_rx_stream::configuration& rx_config,
                               task_executor&                              async_executor,
                               radio_event_notifier&                       notifier) :
    rx_stream(device, rx_config, notifier), tx_stream(device, tx_config, async_executor, notifier)
  {
  }

  // See interface for documentation.
  baseband_gateway_transmitter& get_transmitter() override { return tx_stream; }

  // See interface for documentation.
  baseband_gateway_receiver& get_receiver() override { return rx_stream; }

  // See interface for documentation.
  unsigned get_transmitter_optimal_buffer_size() const override { return tx_stream.get_buffer_size(); }

  // See interface for documentation.
  unsigned get_receiver_optimal_buffer_size() const override { return rx_stream.get_buffer_size(); }

  /// Returns the transmit stream.
  radio_soapy_tx_stream& get_tx_stream() { return tx_stream; }

  /// Returns the receive stream.
  radio_soapy_rx_stream& get_rx_stream() { return rx_stream; }

  /// Returns true if the creation of both streams is successful.
  bool is_successful() const { return tx_stream.is_successful() && rx_stream.is_successful(); }

private:
  /// Receive stream.
  radio_soapy_rx_stream rx_stream;
  /// Transmit stream.
  radio_soapy_tx_stream tx_stream;
};

} // namespace ocudu
