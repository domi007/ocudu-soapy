// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_session_soapy_impl.h"
#include "radio_soapy_driver_traits.h"
#include "ocudu/ocudulog/ocudulog.h"
#include <SoapySDR/Constants.h>
#include <SoapySDR/Formats.h>
#include <SoapySDR/Logger.hpp>
#include <SoapySDR/Time.hpp>
#include <algorithm>
#include <cmath>

using namespace ocudu;

/// Maximum relative difference between the requested and the actual sampling rate.
static constexpr double MAX_SRATE_ERROR = 1e-7;

static const char* direction_to_string(int direction)
{
  return (direction == SOAPY_SDR_TX) ? "transmit" : "receive";
}

/// Returns true if any of the ranges contains the value. An empty list accepts any value.
static bool is_in_range(const SoapySDR::RangeList& ranges, double value)
{
  return ranges.empty() || std::any_of(ranges.begin(), ranges.end(), [value](const SoapySDR::Range& range) {
           return (value >= range.minimum()) && (value <= range.maximum());
         });
}

/// Limits a value to the closest supported one.
static double clamp_to_ranges(const SoapySDR::RangeList& ranges, double value)
{
  if (is_in_range(ranges, value)) {
    return value;
  }
  double best = ranges.front().minimum();
  for (const SoapySDR::Range& range : ranges) {
    double candidate = std::clamp(value, range.minimum(), range.maximum());
    if (std::abs(candidate - value) < std::abs(best - value)) {
      best = candidate;
    }
  }
  return best;
}

static std::string ranges_to_string(const SoapySDR::RangeList& ranges, double scale)
{
  std::string result;
  for (const SoapySDR::Range& range : ranges) {
    fmt::format_to(std::back_inserter(result),
                   "{}[{:g}, {:g}]",
                   result.empty() ? "" : " ",
                   range.minimum() / scale,
                   range.maximum() / scale);
  }
  return result;
}

static std::string join(const std::vector<std::string>& values)
{
  std::string result;
  for (const std::string& value : values) {
    result += (result.empty() ? "" : ", ") + value;
  }
  return result;
}

static SoapySDR::LogLevel to_soapy_log_level(ocudulog::basic_levels level)
{
  switch (level) {
    case ocudulog::basic_levels::debug:
      return SOAPY_SDR_DEBUG;
    case ocudulog::basic_levels::info:
      return SOAPY_SDR_INFO;
    case ocudulog::basic_levels::error:
      return SOAPY_SDR_ERROR;
    default:
      return SOAPY_SDR_WARNING;
  }
}

void radio_session_soapy_impl::device_deleter::operator()(SoapySDR::Device* ptr) const
{
  radio_soapy_exception_handler handler;
  if (!handler.safe_execution([ptr]() { SoapySDR::Device::unmake(ptr); })) {
    fmt::print("Error: failed to close the SoapySDR device. {}.\n", handler.get_error_message());
  }
}

template <typename F>
bool radio_session_soapy_impl::run(const char* description, F&& task)
{
  radio_soapy_exception_handler handler;
  if (!handler.safe_execution(std::forward<F>(task))) {
    fmt::print("Error: failed to {}. {}.\n", description, handler.get_error_message());
    return false;
  }
  return true;
}

bool radio_session_soapy_impl::configure_clock(radio_configuration::clock_sources::source source)
{
  if (source == radio_configuration::clock_sources::source::DEFAULT) {
    return true;
  }

  const std::string name = (source == radio_configuration::clock_sources::source::EXTERNAL) ? "external" : "internal";

  std::vector<std::string> sources;
  if (!run("list the clock sources", [&]() { sources = device->listClockSources(); })) {
    return false;
  }

  if (std::find(sources.begin(), sources.end(), name) != sources.end()) {
    return run("set the clock source", [&]() { device->setClockSource(name); });
  }

  // A device without selectable sources uses its internal clock.
  if (sources.empty() && (name == "internal")) {
    return true;
  }

  fmt::print("Error: the SoapySDR device does not support the {} clock source. Available sources: {}.\n",
             name,
             sources.empty() ? "none" : join(sources));
  return false;
}

bool radio_session_soapy_impl::configure_sampling_rate(int direction, unsigned nof_channels)
{
  for (unsigned channel = 0; channel != nof_channels; ++channel) {
    SoapySDR::RangeList ranges;
    if (!run("read the sampling rate range", [&]() { ranges = device->getSampleRateRange(direction, channel); })) {
      return false;
    }
    if (!is_in_range(ranges, srate_Hz)) {
      fmt::print("Error: the {} sampling rate {:g} MHz is out of the device range {} MHz.\n",
                 direction_to_string(direction),
                 srate_Hz / 1e6,
                 ranges_to_string(ranges, 1e6));
      return false;
    }

    double actual_srate_Hz = 0.0;
    if (!run("set the sampling rate", [&]() {
          device->setSampleRate(direction, channel, srate_Hz);
          actual_srate_Hz = device->getSampleRate(direction, channel);
        })) {
      return false;
    }
    if (std::abs(actual_srate_Hz - srate_Hz) > srate_Hz * MAX_SRATE_ERROR) {
      fmt::print("Error: the device provides a {} sampling rate of {:.6f} MHz instead of {:.6f} MHz.\n",
                 direction_to_string(direction),
                 actual_srate_Hz / 1e6,
                 srate_Hz / 1e6);
      return false;
    }
  }
  return true;
}

bool radio_session_soapy_impl::set_gain(int direction, unsigned channel, double gain_dB)
{
  SoapySDR::Range range;
  if (!run("read the gain range", [&]() { range = device->getGainRange(direction, channel); })) {
    return false;
  }
  if (!is_in_range({range}, gain_dB)) {
    fmt::print("Error: the {} gain {:g} dB is out of the device range {} dB.\n",
               direction_to_string(direction),
               gain_dB,
               ranges_to_string({range}, 1.0));
    return false;
  }
  return run("set the gain", [&]() { device->setGain(direction, channel, gain_dB); });
}

bool radio_session_soapy_impl::set_frequency(int                                      direction,
                                             unsigned                                 channel,
                                             const radio_configuration::lo_frequency& freq)
{
  const bool   has_lo_offset = std::isnormal(freq.lo_frequency_Hz);
  const double lo_freq_Hz    = has_lo_offset ? freq.lo_frequency_Hz : freq.center_frequency_Hz;

  SoapySDR::RangeList ranges;
  if (!run("read the frequency range", [&]() { ranges = device->getFrequencyRange(direction, channel); })) {
    return false;
  }
  if (!is_in_range(ranges, lo_freq_Hz)) {
    fmt::print("Error: the {} frequency {:.3f} MHz is out of the device range {} MHz.\n",
               direction_to_string(direction),
               lo_freq_Hz / 1e6,
               ranges_to_string(ranges, 1e6));
    return false;
  }

  return run("set the frequency", [&]() {
    device->setFrequency(direction, channel, lo_freq_Hz);
    if (has_lo_offset) {
      device->setFrequency(direction, channel, "BB", freq.center_frequency_Hz - lo_freq_Hz);
    }
  });
}

bool radio_session_soapy_impl::configure_channels(int                                direction,
                                                  const radio_configuration::stream& stream,
                                                  const std::string&                 antenna,
                                                  std::optional<double>              bandwidth_Hz)
{
  for (unsigned channel = 0, end = stream.channels.size(); channel != end; ++channel) {
    const radio_configuration::channel& config = stream.channels[channel];

    // Select the antenna.
    std::vector<std::string> antennas;
    std::string              selected;
    if (!run("read the antennas", [&]() { antennas = device->listAntennas(direction, channel); })) {
      return false;
    }
    if (!antenna.empty()) {
      if (std::find(antennas.begin(), antennas.end(), antenna) == antennas.end()) {
        fmt::print("Error: {} antenna '{}' does not exist. Available antennas: {}.\n",
                   direction_to_string(direction),
                   antenna,
                   join(antennas));
        return false;
      }
      if (!run("set the antenna", [&]() { device->setAntenna(direction, channel, antenna); })) {
        return false;
      }
    }

    // Configure the RF chain.
    if (!set_frequency(direction, channel, config.freq) || !set_gain(direction, channel, config.gain_dB)) {
      return false;
    }

    // Configure the analog filter.
    double              actual_bandwidth_Hz = 0.0;
    SoapySDR::RangeList bandwidths;
    if (!run("read the bandwidth range", [&]() { bandwidths = device->getBandwidthRange(direction, channel); })) {
      return false;
    }
    if (bandwidth_Hz && !is_in_range(bandwidths, *bandwidth_Hz)) {
      fmt::print("Error: the {} bandwidth {:g} MHz is out of the device range {} MHz.\n",
                 direction_to_string(direction),
                 *bandwidth_Hz / 1e6,
                 ranges_to_string(bandwidths, 1e6));
      return false;
    }
    if (!bandwidths.empty()) {
      double target_Hz = bandwidth_Hz.value_or(clamp_to_ranges(bandwidths, srate_Hz));
      if (!run("set the bandwidth", [&]() { device->setBandwidth(direction, channel, target_Hz); })) {
        return false;
      }
    }

    if (!run("read the channel configuration", [&]() {
          selected            = device->getAntenna(direction, channel);
          actual_bandwidth_Hz = device->getBandwidth(direction, channel);
        })) {
      return false;
    }
    fmt::print("SoapySDR {} channel {}: antenna={} (available: {}) bandwidth={:g}MHz\n",
               direction_to_string(direction),
               channel,
               selected.empty() ? "unknown" : selected,
               join(antennas),
               actual_bandwidth_Hz / 1e6);
  }
  return true;
}

radio_session_soapy_impl::radio_session_soapy_impl(const radio_configuration::radio& config,
                                                   task_executor&                    async_executor,
                                                   radio_event_notifier&             notifier) :
  srate_Hz(config.sampling_rate_Hz)
{
  const radio_configuration::stream& tx_config = config.tx_streams.front();
  const radio_configuration::stream& rx_config = config.rx_streams.front();
  nof_tx_channels                              = tx_config.channels.size();
  nof_rx_channels                              = rx_config.channels.size();

  std::optional<radio_soapy_device_args> args = parse_radio_soapy_device_args(config.args);
  if (!args) {
    return;
  }

  SoapySDR::setLogLevel(to_soapy_log_level(config.log_level));

  // Open the device.
  if (!run("open the SoapySDR device", [&]() { device.reset(SoapySDR::Device::make(args->device)); })) {
    return;
  }
  if (!device) {
    fmt::print("Error: failed to open the SoapySDR device.\n");
    return;
  }

  // Check the device capabilities.
  std::string driver_key;
  size_t      max_nof_tx_channels = 0;
  size_t      max_nof_rx_channels = 0;
  double      full_scale          = 0.0;
  std::string native_format;
  if (!run("read the device capabilities", [&]() {
        driver_key          = device->getDriverKey();
        max_nof_tx_channels = device->getNumChannels(SOAPY_SDR_TX);
        max_nof_rx_channels = device->getNumChannels(SOAPY_SDR_RX);
      })) {
    return;
  }
  if ((nof_tx_channels > max_nof_tx_channels) || (nof_rx_channels > max_nof_rx_channels)) {
    fmt::print("Error: the configuration requires {} transmit and {} receive channels, but the device provides {} and "
               "{}.\n",
               nof_tx_channels,
               nof_rx_channels,
               max_nof_tx_channels,
               max_nof_rx_channels);
    return;
  }

  // The baseband uses the full range of 16-bit samples.
  if (!run("read the stream format",
           [&]() { native_format = device->getNativeStreamFormat(SOAPY_SDR_TX, 0, full_scale); })) {
    return;
  }
  if ((native_format == SOAPY_SDR_CS16) && (full_scale < INT16_MAX)) {
    fmt::print("Error: the device uses 16-bit samples with a full scale of {:g}, which is not supported.\n",
               full_scale);
    return;
  }

  // Configure the device. The sampling rate comes first because other parameters depend on it.
  if (!configure_clock(config.clock.clock) || !configure_sampling_rate(SOAPY_SDR_RX, nof_rx_channels) ||
      !configure_sampling_rate(SOAPY_SDR_TX, nof_tx_channels) ||
      !configure_channels(SOAPY_SDR_RX, rx_config, args->rx_antenna, args->rx_bandwidth_Hz) ||
      !configure_channels(SOAPY_SDR_TX, tx_config, args->tx_antenna, args->tx_bandwidth_Hz)) {
    return;
  }

  // Select the transport format.
  const bool is_sc12 = (config.otw_format == radio_configuration::over_the_wire_format::SC12);
  if (config.otw_format != radio_configuration::over_the_wire_format::DEFAULT) {
    args->stream["linkFormat"] = is_sc12 ? SOAPY_SDR_CS12 : SOAPY_SDR_CS16;
  }

  // Create the streams.
  radio_soapy_tx_stream::configuration tx_stream_config = {
      .stream_id   = 0,
      .srate_Hz    = srate_Hz,
      .channels    = {},
      .args        = args->stream,
      .packet_size = get_radio_soapy_driver_traits(driver_key, std::max(nof_tx_channels, nof_rx_channels), is_sc12)
                         .tx_packet_size};
  for (unsigned channel = 0; channel != nof_tx_channels; ++channel) {
    tx_stream_config.channels.push_back(channel);
  }
  radio_soapy_rx_stream::configuration rx_stream_config = {
      .stream_id = 0, .srate_Hz = srate_Hz, .channels = {}, .args = args->stream};
  for (unsigned channel = 0; channel != nof_rx_channels; ++channel) {
    rx_stream_config.channels.push_back(channel);
  }
  gateway = std::make_unique<radio_soapy_baseband_gateway>(
      *device, tx_stream_config, rx_stream_config, async_executor, notifier);

  init_successful = gateway->is_successful();
}

baseband_gateway& radio_session_soapy_impl::get_baseband_gateway(unsigned stream_id)
{
  ocudu_assert(stream_id == 0, "Invalid stream identifier {}.", stream_id);
  return *gateway;
}

baseband_gateway_timestamp radio_session_soapy_impl::read_current_time()
{
  long long time_ns = 0;
  run("read the device time", [&]() { time_ns = device->getHardwareTime(); });
  return SoapySDR::timeNsToTicks(time_ns, srate_Hz);
}

void radio_session_soapy_impl::start(baseband_gateway_timestamp init_time)
{
  // Some devices start counting time when the first stream starts.
  if (!gateway->get_rx_stream().start(init_time) || !gateway->get_tx_stream().start()) {
    fmt::print("Error: failed to start the SoapySDR radio.\n");
  }
}

void radio_session_soapy_impl::stop()
{
  gateway->get_tx_stream().stop();
  gateway->get_rx_stream().stop();
}

void* radio_session_soapy_impl::query(radio_capability_key key)
{
  if (key == get_radio_capability_key<radio_tx_gain_control>()) {
    return static_cast<radio_tx_gain_control*>(this);
  }
  if (key == get_radio_capability_key<radio_rx_gain_control>()) {
    return static_cast<radio_rx_gain_control*>(this);
  }
  if (key == get_radio_capability_key<radio_tx_frequency_control>()) {
    return static_cast<radio_tx_frequency_control*>(this);
  }
  if (key == get_radio_capability_key<radio_rx_frequency_control>()) {
    return static_cast<radio_rx_frequency_control*>(this);
  }
  return nullptr;
}

bool radio_session_soapy_impl::set_tx_gain(unsigned port_id, double gain_dB)
{
  return (port_id < nof_tx_channels) && set_gain(SOAPY_SDR_TX, port_id, gain_dB);
}

bool radio_session_soapy_impl::set_rx_gain(unsigned port_id, double gain_dB)
{
  return (port_id < nof_rx_channels) && set_gain(SOAPY_SDR_RX, port_id, gain_dB);
}

bool radio_session_soapy_impl::set_tx_freq(unsigned stream_id, double center_freq_Hz)
{
  if (stream_id != 0) {
    return false;
  }
  for (unsigned channel = 0; channel != nof_tx_channels; ++channel) {
    if (!set_frequency(SOAPY_SDR_TX, channel, {.center_frequency_Hz = center_freq_Hz, .lo_frequency_Hz = 0.0})) {
      return false;
    }
  }
  return true;
}

bool radio_session_soapy_impl::set_rx_freq(unsigned stream_id, double center_freq_Hz)
{
  if (stream_id != 0) {
    return false;
  }
  for (unsigned channel = 0; channel != nof_rx_channels; ++channel) {
    if (!set_frequency(SOAPY_SDR_RX, channel, {.center_frequency_Hz = center_freq_Hz, .lo_frequency_Hz = 0.0})) {
      return false;
    }
  }
  return true;
}
