// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include <SoapySDR/Types.hpp>
#include <optional>
#include <string>

namespace ocudu {

/// \brief SoapySDR device arguments.
///
/// The radio consumes the arguments listed below. The remaining ones select and configure the SoapySDR device.
struct radio_soapy_device_args {
  /// Arguments for the SoapySDR device.
  SoapySDR::Kwargs device;
  /// Arguments for the SoapySDR streams, given with the prefix \c stream_.
  SoapySDR::Kwargs stream;
  /// Transmit antenna name (\c tx_antenna). The driver selects it if empty.
  std::string tx_antenna;
  /// Receive antenna name (\c rx_antenna). The driver selects it if empty.
  std::string rx_antenna;
  /// Transmit analog filter bandwidth in Hz (\c tx_bandwidth). It follows the sampling rate if absent.
  std::optional<double> tx_bandwidth_Hz;
  /// Receive analog filter bandwidth in Hz (\c rx_bandwidth). It follows the sampling rate if absent.
  std::optional<double> rx_bandwidth_Hz;
};

/// \brief Parses a comma-separated list of <tt>key=value</tt> pairs.
/// \return The parsed arguments, or \c std::nullopt if the list is malformed.
std::optional<radio_soapy_device_args> parse_radio_soapy_device_args(const std::string& args);

} // namespace ocudu
