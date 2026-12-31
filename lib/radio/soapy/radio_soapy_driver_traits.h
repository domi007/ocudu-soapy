// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#pragma once

#include <string>

namespace ocudu {

/// Characteristics of a SoapySDR driver that the SoapySDR interface does not expose.
struct radio_soapy_driver_traits {
  /// \brief Number of samples per channel that fill a whole number of transmit transport packets. Zero if unknown.
  ///
  /// If it is known, the radio writes complete packets and requests their immediate transmission.
  unsigned tx_packet_size = 0;
};

/// \brief Gets the characteristics of a driver.
/// \param[in] driver_key   SoapySDR driver identifier.
/// \param[in] nof_channels Maximum number of channels among the transmit and receive streams.
/// \param[in] is_sc12      Set to true if the transport carries 12-bit samples.
inline radio_soapy_driver_traits
get_radio_soapy_driver_traits(const std::string& driver_key, unsigned nof_channels, bool is_sc12)
{
  // The drivers of LMS7002M based boards accumulate packets before starting a transfer unless the write ends a burst.
  // They pad the last packet of a burst with zeros up to the bus width, and the zeros overlap in time with the samples
  // that follow. The packets carry 4080 bytes of samples in the USB boards and about 1 kB in the PCIe boards. The sizes
  // below require no padding for any of them.
  if ((driver_key == "limesuiteng") || (driver_key == "lime")) {
    return {.tx_packet_size = (is_sc12 ? 4080U : 1020U) / nof_channels};
  }

  return {};
}

} // namespace ocudu
