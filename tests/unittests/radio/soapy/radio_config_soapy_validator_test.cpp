// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_config_soapy_validator.h"
#include "radio_soapy_device_args.h"
#include "radio_soapy_driver_traits.h"
#include <cmath>
#include <functional>
#include <gtest/gtest.h>

using namespace ocudu;

static radio_configuration::radio make_config()
{
  radio_configuration::channel channel = {};
  channel.freq.center_frequency_Hz     = 3.45e9;
  channel.gain_dB                      = 30.0;

  radio_configuration::stream stream;
  stream.channels.push_back(channel);

  radio_configuration::radio config = {};
  config.clock                      = {radio_configuration::clock_sources::source::DEFAULT,
                                       radio_configuration::clock_sources::source::DEFAULT};
  config.tx_streams.push_back(stream);
  config.rx_streams.push_back(stream);
  config.sampling_rate_Hz = 23.04e6;
  config.otw_format       = radio_configuration::over_the_wire_format::DEFAULT;
  config.tx_mode          = radio_configuration::transmission_mode::continuous;
  return config;
}

TEST(radio_config_soapy_validator_test, valid_configuration_passes)
{
  ASSERT_TRUE(radio_config_soapy_validator().is_configuration_valid(make_config()));
}

TEST(radio_config_soapy_validator_test, invalid_configurations_fail)
{
  using mutation                                                = std::function<void(radio_configuration::radio&)>;
  const std::vector<std::pair<const char*, mutation>> mutations = {
      {"two streams", [](auto& c) { c.tx_streams.push_back(c.tx_streams.front()); }},
      {"no receive stream", [](auto& c) { c.rx_streams.clear(); }},
      {"no channels", [](auto& c) { c.rx_streams.front().channels.clear(); }},
      {"zero frequency", [](auto& c) { c.tx_streams.front().channels.front().freq.center_frequency_Hz = 0; }},
      {"NaN LO", [](auto& c) { c.tx_streams.front().channels.front().freq.lo_frequency_Hz = NAN; }},
      {"NaN gain", [](auto& c) { c.rx_streams.front().channels.front().gain_dB = NAN; }},
      {"zero rate", [](auto& c) { c.sampling_rate_Hz = 0; }},
      {"sc8", [](auto& c) { c.otw_format = radio_configuration::over_the_wire_format::SC8; }},
      {"discontinuous", [](auto& c) { c.tx_mode = radio_configuration::transmission_mode::discontinuous; }},
      {"same port", [](auto& c) { c.tx_mode = radio_configuration::transmission_mode::same_port; }},
      {"GPSDO clock", [](auto& c) { c.clock.clock = radio_configuration::clock_sources::source::GPSDO; }},
      {"external sync", [](auto& c) { c.clock.sync = radio_configuration::clock_sources::source::EXTERNAL; }}};

  for (const auto& [name, mutate] : mutations) {
    radio_configuration::radio config = make_config();
    mutate(config);
    EXPECT_FALSE(radio_config_soapy_validator().is_configuration_valid(config)) << name;
  }
}

TEST(radio_soapy_device_args_test, splits_arguments)
{
  auto args = parse_radio_soapy_device_args("driver=limesuiteng, serial=1234,rx_antenna=LNAH,tx_antenna=Band1,"
                                            "rx_bandwidth=20e6,stream_latency=0");
  ASSERT_TRUE(args.has_value());
  EXPECT_EQ(args->device, (SoapySDR::Kwargs{{"driver", "limesuiteng"}, {"serial", "1234"}}));
  EXPECT_EQ(args->stream, (SoapySDR::Kwargs{{"latency", "0"}}));
  EXPECT_EQ(args->rx_antenna, "LNAH");
  EXPECT_EQ(args->tx_antenna, "Band1");
  EXPECT_EQ(args->rx_bandwidth_Hz, 20e6);
  EXPECT_FALSE(args->tx_bandwidth_Hz.has_value());
}

TEST(radio_soapy_device_args_test, rejects_invalid_bandwidth)
{
  EXPECT_FALSE(parse_radio_soapy_device_args("tx_bandwidth=wide").has_value());
  EXPECT_FALSE(parse_radio_soapy_device_args("rx_bandwidth=-1").has_value());
}

/// Checks that the last packet of a write requires no padding, given a packet size and bus width in bytes.
static bool requires_no_padding(unsigned nof_samples, unsigned max_samples, unsigned frame_bytes)
{
  static constexpr unsigned header_bytes = 16;
  static constexpr unsigned bus_bytes    = 32;
  unsigned                  tail         = nof_samples % max_samples;
  return (tail == 0) || ((header_bytes + tail * frame_bytes) % bus_bytes == 0);
}

TEST(radio_soapy_driver_traits_test, lime_packets_require_no_padding)
{
  for (unsigned nof_channels : {1U, 2U}) {
    for (bool is_sc12 : {false, true}) {
      unsigned size  = get_radio_soapy_driver_traits("limesuiteng", nof_channels, is_sc12).tx_packet_size;
      unsigned frame = (is_sc12 ? 3 : 4) * nof_channels;

      // USB boards only accept complete packets of 4080 bytes.
      EXPECT_EQ(size * frame % 4080, 0);

      // PCIe boards use the largest packet of up to 256 samples that is a multiple of the bus width.
      unsigned pcie_samples = 256 / nof_channels;
      while ((16 + pcie_samples * frame) % 32 != 0) {
        --pcie_samples;
      }
      EXPECT_TRUE(requires_no_padding(size, pcie_samples, frame)) << nof_channels << " " << is_sc12;
    }
  }
  EXPECT_EQ(get_radio_soapy_driver_traits("other", 1, false).tx_packet_size, 0);
}
