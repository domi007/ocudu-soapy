// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_soapy_device_args.h"
#include "fmt/base.h"
#include <cmath>
#include <cstdlib>

using namespace ocudu;

static constexpr std::string_view stream_prefix = "stream_";

static std::optional<double> parse_bandwidth(const std::string& value)
{
  char*  end    = nullptr;
  double result = std::strtod(value.c_str(), &end);
  if ((end == value.c_str()) || (*end != '\0') || !std::isnormal(result) || (result < 0.0)) {
    return std::nullopt;
  }
  return result;
}

std::optional<radio_soapy_device_args> ocudu::parse_radio_soapy_device_args(const std::string& args)
{
  radio_soapy_device_args result;

  for (const auto& [key, value] : SoapySDR::KwargsFromString(args)) {
    if (key.empty()) {
      fmt::print("Malformed SoapySDR device arguments '{}'.\n", args);
      return std::nullopt;
    }

    if (key == "tx_antenna") {
      result.tx_antenna = value;
    } else if (key == "rx_antenna") {
      result.rx_antenna = value;
    } else if ((key == "tx_bandwidth") || (key == "rx_bandwidth")) {
      std::optional<double> bandwidth = parse_bandwidth(value);
      if (!bandwidth) {
        fmt::print(
            "Invalid SoapySDR device argument '{}={}'. The bandwidth must be a positive number in Hz.\n", key, value);
        return std::nullopt;
      }
      ((key == "tx_bandwidth") ? result.tx_bandwidth_Hz : result.rx_bandwidth_Hz) = bandwidth;
    } else if (key.compare(0, stream_prefix.size(), stream_prefix) == 0) {
      result.stream[key.substr(stream_prefix.size())] = value;
    } else {
      result.device[key] = value;
    }
  }

  return result;
}
