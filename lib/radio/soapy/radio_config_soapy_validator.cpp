// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_config_soapy_validator.h"
#include "fmt/base.h"
#include <cmath>

using namespace ocudu;

static bool validate_stream(const radio_configuration::stream& stream, const char* direction)
{
  if (stream.channels.empty()) {
    fmt::print("The {} stream must contain at least one channel.\n", direction);
    return false;
  }

  for (const radio_configuration::channel& channel : stream.channels) {
    if (!std::isnormal(channel.freq.center_frequency_Hz) || (channel.freq.center_frequency_Hz < 0.0)) {
      fmt::print("The {} center frequency must be a positive number.\n", direction);
      return false;
    }
    if (!std::isfinite(channel.freq.lo_frequency_Hz) || (channel.freq.lo_frequency_Hz < 0.0)) {
      fmt::print("The {} LO frequency must be zero or a positive number.\n", direction);
      return false;
    }
    if (!std::isfinite(channel.gain_dB)) {
      fmt::print("The {} gain must be a finite number.\n", direction);
      return false;
    }
  }

  return true;
}

bool radio_config_soapy_validator::is_configuration_valid(const radio_configuration::radio& config) const
{
  // SoapySDR devices expose one stream per direction.
  if ((config.tx_streams.size() != 1) || (config.rx_streams.size() != 1)) {
    fmt::print("SoapySDR radios support exactly one transmit and one receive stream, i.e., one cell.\n");
    return false;
  }

  if (!validate_stream(config.tx_streams.front(), "transmit") ||
      !validate_stream(config.rx_streams.front(), "receive")) {
    return false;
  }

  if (!std::isnormal(config.sampling_rate_Hz) || (config.sampling_rate_Hz < 0.0)) {
    fmt::print("The sampling rate must be a positive number.\n");
    return false;
  }

  if (config.otw_format == radio_configuration::over_the_wire_format::SC8) {
    fmt::print("SoapySDR radios do not support the sc8 over-the-wire format.\n");
    return false;
  }

  if (config.tx_mode != radio_configuration::transmission_mode::continuous) {
    fmt::print("SoapySDR radios only support the continuous transmission mode.\n");
    return false;
  }

  if (config.clock.clock == radio_configuration::clock_sources::source::GPSDO) {
    fmt::print("SoapySDR radios do not support the GPSDO clock source.\n");
    return false;
  }

  if ((config.clock.sync != radio_configuration::clock_sources::source::DEFAULT) &&
      (config.clock.sync != radio_configuration::clock_sources::source::INTERNAL)) {
    fmt::print("SoapySDR radios only support the default and internal synchronization sources.\n");
    return false;
  }

  return true;
}
