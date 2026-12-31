// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "radio_factory_soapy_impl.h"
#include "ocudu/gateways/baseband/baseband_gateway_receiver.h"
#include "ocudu/gateways/baseband/baseband_gateway_transmitter.h"
#include "ocudu/gateways/baseband/buffer/baseband_gateway_buffer_dynamic.h"
#include "ocudu/radio/capabilities/radio_rx_frequency_control.h"
#include "ocudu/radio/capabilities/radio_tx_gain_control.h"
#include "ocudu/support/executors/manual_task_worker.h"
#include <SoapySDR/Constants.h>
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Errors.h>
#include <SoapySDR/Formats.h>
#include <SoapySDR/Registry.hpp>
#include <SoapySDR/Time.hpp>
#include <algorithm>
#include <atomic>
#include <gtest/gtest.h>
#include <map>
#include <thread>

using namespace ocudu;

namespace {

constexpr double   srate_Hz    = 23.04e6;
constexpr unsigned packet_size = 1020;
/// Number of samples that the receiver reads at once.
constexpr unsigned block_size = 2304;

/// Sample that identifies a time and a channel.
ci16_t make_sample(uint64_t ts, unsigned channel)
{
  return {static_cast<int16_t>(ts & 0x7fff), static_cast<int16_t>(((ts >> 15) & 0xfff) | ((channel + 1) << 12))};
}

/// Shared state of the fake device.
struct fake_device_state {
  struct write_entry {
    uint64_t                         ts;
    int                              flags;
    std::vector<std::vector<ci16_t>> samples;
  };

  // Device characteristics.
  std::string              driver_key      = "limesuiteng";
  size_t                   nof_tx_channels = 1;
  size_t                   nof_rx_channels = 1;
  double                   srate_error     = 0.0;
  size_t                   max_write       = 1U << 20U;
  std::vector<std::string> clock_sources   = {};
  double                   full_scale      = 32767;

  // Receiver behavior.
  uint64_t                     rx_ts = 0;
  std::map<uint64_t, uint64_t> gaps;
  std::vector<int>             read_errors;

  // Transmitter behavior.
  int                      status = SOAPY_SDR_TIMEOUT;
  std::vector<int>         write_errors;
  std::vector<write_entry> writes;

  // Records.
  unsigned                        nof_open_streams = 0;
  unsigned                        nof_devices      = 0;
  std::map<int, SoapySDR::Kwargs> stream_args;
  std::map<int, double>           gains;
  std::map<int, double>           freqs;
  std::map<int, double>           bb_freqs;
  std::map<int, double>           bandwidths;
  std::map<int, std::string>      antennas;
  std::string                     clock_source;
};

fake_device_state state;

/// Number of active streams. The fixture polls it while another thread stops the radio.
std::atomic<unsigned> nof_active_streams = {0};

class fake_device : public SoapySDR::Device
{
public:
  fake_device() { ++state.nof_devices; }
  ~fake_device() override { --state.nof_devices; }

  std::string getDriverKey() const override { return state.driver_key; }
  size_t      getNumChannels(const int direction) const override
  {
    return (direction == SOAPY_SDR_TX) ? state.nof_tx_channels : state.nof_rx_channels;
  }
  std::string getNativeStreamFormat(const int, const size_t, double& full_scale) const override
  {
    full_scale = state.full_scale;
    return SOAPY_SDR_CS16;
  }

  SoapySDR::Stream* setupStream(const int                  direction,
                                const std::string&         format,
                                const std::vector<size_t>& channels,
                                const SoapySDR::Kwargs&    args) override
  {
    EXPECT_EQ(format, SOAPY_SDR_CS16);
    EXPECT_GT(srate[direction], 0) << "The sampling rate must be set before the stream";
    ++state.nof_open_streams;
    state.stream_args[direction]   = args;
    nof_stream_channels[direction] = channels.size();
    return reinterpret_cast<SoapySDR::Stream*>(&nof_stream_channels[direction]);
  }
  void   closeStream(SoapySDR::Stream*) override { --state.nof_open_streams; }
  size_t getStreamMTU(SoapySDR::Stream*) const override { return 8160; }
  int    activateStream(SoapySDR::Stream*, const int, const long long, const size_t) override
  {
    ++nof_active_streams;
    return 0;
  }
  int deactivateStream(SoapySDR::Stream*, const int, const long long) override
  {
    --nof_active_streams;
    return 0;
  }

  int readStream(SoapySDR::Stream* stream,
                 void* const*      buffs,
                 const size_t      nof_elements,
                 int&              flags,
                 long long&        time_ns,
                 const long) override
  {
    if (!state.read_errors.empty()) {
      int error = state.read_errors.front();
      state.read_errors.erase(state.read_errors.begin());
      return error;
    }

    // Apply a gap at the current position, and stop reading at the next one.
    if (auto it = state.gaps.find(state.rx_ts); it != state.gaps.end()) {
      state.rx_ts += it->second;
      state.gaps.erase(it);
    }
    size_t count = nof_elements;
    if (auto it = state.gaps.upper_bound(state.rx_ts); it != state.gaps.end()) {
      count = std::min<size_t>(count, it->first - state.rx_ts);
    }

    for (unsigned channel = 0; channel != *reinterpret_cast<size_t*>(stream); ++channel) {
      auto* samples = static_cast<ci16_t*>(buffs[channel]);
      for (size_t i = 0; i != count; ++i) {
        samples[i] = make_sample(state.rx_ts + i, channel);
      }
    }
    flags   = SOAPY_SDR_HAS_TIME;
    time_ns = SoapySDR::ticksToTimeNs(state.rx_ts, srate_Hz);
    state.rx_ts += count;
    return static_cast<int>(count);
  }

  int writeStream(SoapySDR::Stream*  stream,
                  const void* const* buffs,
                  const size_t       nof_elements,
                  int&               flags,
                  const long long    time_ns,
                  const long) override
  {
    if (!state.write_errors.empty()) {
      int error = state.write_errors.front();
      state.write_errors.erase(state.write_errors.begin());
      return error;
    }
    size_t count = std::min(nof_elements, state.max_write);
    auto&  entry = state.writes.emplace_back();
    entry.ts     = SoapySDR::timeNsToTicks(time_ns, srate_Hz);
    entry.flags  = flags;
    for (unsigned channel = 0; channel != *reinterpret_cast<size_t*>(stream); ++channel) {
      const auto* samples = static_cast<const ci16_t*>(buffs[channel]);
      entry.samples.emplace_back(samples, samples + count);
    }
    return static_cast<int>(count);
  }

  int readStreamStatus(SoapySDR::Stream*, size_t&, int&, long long&, const long) override { return state.status; }

  std::vector<std::string> listAntennas(const int, const size_t) const override { return {"NONE", "A", "B"}; }
  void                     setAntenna(const int direction, const size_t, const std::string& name) override
  {
    state.antennas[direction] = name;
  }
  std::string getAntenna(const int direction, const size_t) const override { return state.antennas[direction]; }

  void setGain(const int direction, const size_t, const double value) override { state.gains[direction] = value; }
  SoapySDR::Range getGainRange(const int, const size_t) const override { return {0, 60}; }

  void setFrequency(const int direction, const size_t, const double freq, const SoapySDR::Kwargs&) override
  {
    state.freqs[direction] = freq;
  }
  void setFrequency(const int          direction,
                    const size_t       channel,
                    const std::string& name,
                    const double       freq,
                    const SoapySDR::Kwargs&) override
  {
    if (name != "BB") {
      throw std::runtime_error("unknown name");
    }
    state.bb_freqs[direction] = freq;
  }
  SoapySDR::RangeList getFrequencyRange(const int, const size_t) const override { return {{10e6, 3.5e9}}; }

  void   setSampleRate(const int direction, const size_t, const double rate) override { srate[direction] = rate; }
  double getSampleRate(const int direction, const size_t) const override
  {
    return srate[direction] * (1.0 + state.srate_error);
  }
  SoapySDR::RangeList getSampleRateRange(const int, const size_t) const override { return {{100e3, 30.72e6}}; }

  void   setBandwidth(const int direction, const size_t, const double bw) override { state.bandwidths[direction] = bw; }
  double getBandwidth(const int direction, const size_t) const override { return state.bandwidths[direction]; }
  SoapySDR::RangeList getBandwidthRange(const int, const size_t) const override { return {{5e6, 20e6}}; }

  std::vector<std::string> listClockSources() const override { return state.clock_sources; }
  void                     setClockSource(const std::string& source) override { state.clock_source = source; }

  bool      hasHardwareTime(const std::string&) const override { return true; }
  long long getHardwareTime(const std::string&) const override
  {
    return SoapySDR::ticksToTimeNs(state.rx_ts, srate_Hz);
  }

private:
  double srate[2]               = {};
  size_t nof_stream_channels[2] = {};
};

const SoapySDR::Registry fake_registry(
    "ocudu_fake",
    [](const SoapySDR::Kwargs& args) -> SoapySDR::KwargsList {
      auto it = args.find("driver");
      return ((it != args.end()) && (it->second == "ocudu_fake")) ? SoapySDR::KwargsList{{}} : SoapySDR::KwargsList{};
    },
    [](const SoapySDR::Kwargs&) -> SoapySDR::Device* { return new fake_device; },
    SOAPY_SDR_ABI_VERSION);

class event_spy : public radio_event_notifier
{
public:
  void on_radio_rt_event(const event_description& description) override { events.push_back(description); }

  /// Counts the events of a type.
  unsigned count(radio_event_type type) const
  {
    return std::count_if(events.begin(), events.end(), [type](const auto& event) { return event.type == type; });
  }

  std::vector<event_description> events;
};

class radio_soapy_fixture : public ::testing::Test
{
protected:
  void SetUp() override
  {
    state              = {};
    nof_active_streams = 0;

    radio_configuration::channel channel = {};
    channel.freq.center_frequency_Hz     = 3.45e9;
    channel.gain_dB                      = 30.0;
    radio_configuration::stream stream;
    stream.channels.push_back(channel);

    config.clock = {radio_configuration::clock_sources::source::DEFAULT,
                    radio_configuration::clock_sources::source::DEFAULT};
    config.tx_streams.push_back(stream);
    config.rx_streams.push_back(stream);
    config.sampling_rate_Hz = srate_Hz;
    config.otw_format       = radio_configuration::over_the_wire_format::DEFAULT;
    config.tx_mode          = radio_configuration::transmission_mode::continuous;
    config.args             = "driver=ocudu_fake";
    config.log_level        = ocudulog::basic_levels::error;
  }

  void TearDown() override
  {
    if (started) {
      // The pending status task holds a stop token.
      std::thread stopper([this]() { radio->stop(); });
      while (nof_active_streams != 0) {
        worker.run_pending_tasks();
        std::this_thread::yield();
      }
      stopper.join();
      worker.run_pending_tasks();
    }
    radio.reset();
    EXPECT_EQ(state.nof_open_streams, 0);
    EXPECT_EQ(state.nof_devices, 0);
  }

  /// Sets the number of channels in the configuration and the device.
  void set_channels(unsigned nof_tx, unsigned nof_rx)
  {
    state.nof_tx_channels = nof_tx;
    state.nof_rx_channels = nof_rx;
    config.tx_streams.front().channels.resize(nof_tx, config.tx_streams.front().channels.front());
    config.rx_streams.front().channels.resize(nof_rx, config.rx_streams.front().channels.front());
  }

  bool create()
  {
    radio = radio_factory_soapy_impl().create(config, worker, spy);
    return radio != nullptr;
  }

  void start(uint64_t init_time)
  {
    ASSERT_TRUE(create());
    radio->start(init_time);
    started = true;
  }

  /// Receives a block. Checks its timestamp and samples, which are zero inside of the given gap.
  void receive_and_check(uint64_t expected_ts, unsigned nof_samples, uint64_t gap_start = 0, uint64_t gap_end = 0)
  {
    unsigned                        nof_channels = config.rx_streams.front().channels.size();
    baseband_gateway_buffer_dynamic buffer(nof_channels, nof_samples);
    auto metadata = radio->get_baseband_gateway(0).get_receiver().receive(buffer.get_writer());
    ASSERT_EQ(metadata.ts, expected_ts);
    for (unsigned channel = 0; channel != nof_channels; ++channel) {
      for (unsigned i = 0; i != nof_samples; ++i) {
        uint64_t ts       = expected_ts + i;
        ci16_t   expected = ((ts >= gap_start) && (ts < gap_end)) ? ci16_t() : make_sample(ts, channel);
        ASSERT_EQ(buffer[channel][i], expected) << "ts=" << ts << " channel=" << channel;
      }
    }
  }

  void transmit(uint64_t ts, unsigned nof_samples)
  {
    unsigned                        nof_channels = config.tx_streams.front().channels.size();
    baseband_gateway_buffer_dynamic buffer(nof_channels, nof_samples);
    for (unsigned channel = 0; channel != nof_channels; ++channel) {
      for (unsigned i = 0; i != nof_samples; ++i) {
        buffer[channel][i] = make_sample(ts + i, channel);
      }
    }
    radio->get_baseband_gateway(0).get_transmitter().transmit(buffer.get_reader(), {.ts = ts, .is_empty = false});
  }

  /// Checks that the writes are contiguous from a time and carry the samples of their timestamps.
  uint64_t check_writes(uint64_t start_ts, uint64_t gap_start = 0, uint64_t gap_end = 0)
  {
    uint64_t ts = start_ts;
    for (const auto& entry : state.writes) {
      EXPECT_EQ(entry.ts, ts);
      EXPECT_NE(entry.flags & SOAPY_SDR_HAS_TIME, 0);
      EXPECT_EQ(entry.samples.size(), config.tx_streams.front().channels.size());
      for (unsigned channel = 0; channel != entry.samples.size(); ++channel) {
        for (unsigned i = 0; i != entry.samples[channel].size(); ++i) {
          uint64_t sample_ts = entry.ts + i;
          ci16_t   expected =
              ((sample_ts >= gap_start) && (sample_ts < gap_end)) ? ci16_t() : make_sample(sample_ts, channel);
          EXPECT_EQ(entry.samples[channel][i], expected) << "ts=" << sample_ts;
        }
      }
      ts += entry.samples.front().size();
    }
    return ts;
  }

  radio_configuration::radio     config = {};
  event_spy                      spy;
  manual_task_worker             worker{64};
  std::unique_ptr<radio_session> radio;
  bool                           started = false;
};

/// Fixture for different number of transmit and receive channels.
class radio_soapy_channels_fixture : public radio_soapy_fixture,
                                     public ::testing::WithParamInterface<std::pair<unsigned, unsigned>>
{};

TEST_P(radio_soapy_channels_fixture, streams_are_contiguous)
{
  set_channels(GetParam().first, GetParam().second);
  start(230400);

  uint64_t rx_ts = 230400;
  uint64_t tx_ts = rx_ts + 23040;
  for (unsigned nof_samples : {11520U, 1024U, 1U, 777U, 2304U, 11520U}) {
    receive_and_check(rx_ts, nof_samples);
    rx_ts += nof_samples;
    transmit(tx_ts, nof_samples);
    tx_ts += nof_samples;
  }

  unsigned packet  = packet_size / std::max(GetParam().first, GetParam().second);
  uint64_t last_ts = check_writes(230400 + 23040);
  EXPECT_LE(last_ts, tx_ts);
  EXPECT_LT(tx_ts - last_ts, packet);
  for (const auto& entry : state.writes) {
    EXPECT_EQ(entry.samples.front().size() % packet, 0);
  }
  EXPECT_NE(state.writes.back().flags & SOAPY_SDR_END_BURST, 0);
  EXPECT_TRUE(spy.events.empty());
}

INSTANTIATE_TEST_SUITE_P(radio_soapy_test,
                         radio_soapy_channels_fixture,
                         ::testing::Values(std::make_pair(1U, 1U), std::make_pair(2U, 2U), std::make_pair(1U, 2U)));

TEST_F(radio_soapy_fixture, lost_samples_become_zeros)
{
  start(1000);
  state.gaps[1000 + 5000] = 3000;

  receive_and_check(1000, 4000);
  receive_and_check(5000, 2000, 6000, 9000);
  receive_and_check(7000, 1000, 6000, 9000);
  receive_and_check(8000, 4000, 6000, 9000);
  EXPECT_EQ(spy.count(radio_event_type::OVERFLOW), 1);
  EXPECT_EQ(spy.events.size(), 1);
}

TEST_F(radio_soapy_fixture, reported_overflow_notifies_once)
{
  start(0);
  receive_and_check(0, block_size);
  state.gaps[block_size] = 500;
  state.read_errors      = {SOAPY_SDR_OVERFLOW};
  receive_and_check(block_size, 2000, block_size, block_size + 500);
  EXPECT_EQ(spy.count(radio_event_type::OVERFLOW), 1);
}

TEST_F(radio_soapy_fixture, late_start_keeps_the_requested_time)
{
  start(1000);
  state.rx_ts = 1500;
  receive_and_check(1000, 2000, 1000, 1500);
}

TEST_F(radio_soapy_fixture, receive_failure_keeps_the_time)
{
  start(0);
  receive_and_check(0, block_size);
  state.read_errors = {SOAPY_SDR_STREAM_ERROR};
  receive_and_check(block_size, 500, block_size, block_size + 500);
  EXPECT_EQ(spy.count(radio_event_type::OTHER), 1);

  // The samples that correspond to the failed reception are discarded.
  receive_and_check(block_size + 500, 500);
}

TEST_F(radio_soapy_fixture, read_timeouts_are_retried)
{
  start(0);
  state.read_errors = {SOAPY_SDR_TIMEOUT, 0, SOAPY_SDR_TIMEOUT};
  receive_and_check(0, 1000);
  EXPECT_TRUE(spy.events.empty());
}

TEST_F(radio_soapy_fixture, partial_writes_are_resumed)
{
  state.max_write = 300;
  start(0);
  transmit(5000, 4080);
  EXPECT_EQ(check_writes(5000), 9080);
}

TEST_F(radio_soapy_fixture, unknown_drivers_get_the_samples_as_they_come)
{
  state.driver_key = "other";
  start(0);
  transmit(5000, 777);
  transmit(5777, 10);
  ASSERT_EQ(state.writes.size(), 2);
  EXPECT_EQ(check_writes(5000), 5787);
  EXPECT_EQ(state.writes.back().flags & SOAPY_SDR_END_BURST, 0);
}

TEST_F(radio_soapy_fixture, short_transmit_gap_is_filled)
{
  start(0);
  transmit(5000, 100);
  transmit(5150, 2000);
  EXPECT_EQ(check_writes(5000, 5100, 5150), 5000 + 2 * packet_size);
}

TEST_F(radio_soapy_fixture, long_transmit_gap_completes_the_packet)
{
  start(0);
  transmit(5000, 100);
  transmit(9000, packet_size);
  ASSERT_EQ(state.writes.size(), 2);
  EXPECT_EQ(state.writes[0].ts, 5000);
  EXPECT_EQ(state.writes[0].samples.front()[99], make_sample(5099, 0));
  EXPECT_EQ(state.writes[0].samples.front()[100], ci16_t());
  EXPECT_EQ(state.writes[1].ts, 9000);
  EXPECT_EQ(state.writes[1].samples.front()[0], make_sample(9000, 0));
}

TEST_F(radio_soapy_fixture, overlapping_transmission_is_trimmed)
{
  start(0);
  transmit(5000, 100);
  transmit(5090, 2000);
  EXPECT_EQ(check_writes(5000), 5000 + 2 * packet_size);
}

TEST_F(radio_soapy_fixture, late_transmissions_are_notified_every_time)
{
  start(0);
  state.rx_ts = 10000;
  transmit(5000, 1020);
  transmit(6020, 1020);
  EXPECT_EQ(spy.count(radio_event_type::LATE), 2);
  transmit(20000, 1020);
  EXPECT_EQ(spy.count(radio_event_type::LATE), 2);
}

TEST_F(radio_soapy_fixture, write_errors_are_notified)
{
  start(0);
  state.write_errors = {SOAPY_SDR_TIME_ERROR};
  transmit(5000, 1020);
  EXPECT_EQ(spy.count(radio_event_type::LATE), 1);
  state.write_errors = {SOAPY_SDR_TIMEOUT};
  transmit(6020, 1020);
  EXPECT_EQ(spy.count(radio_event_type::OTHER), 1);
}

TEST_F(radio_soapy_fixture, persistent_status_is_notified_once)
{
  start(0);
  state.status = SOAPY_SDR_UNDERFLOW;
  for (unsigned i = 0; i != 5; ++i) {
    worker.run_next_blocking();
  }
  EXPECT_EQ(spy.count(radio_event_type::UNDERFLOW), 1);

  // A new error is notified after the previous one clears.
  state.status = SOAPY_SDR_TIMEOUT;
  worker.run_next_blocking();
  state.status = SOAPY_SDR_UNDERFLOW;
  worker.run_next_blocking();
  EXPECT_EQ(spy.count(radio_event_type::UNDERFLOW), 2);
}

TEST_F(radio_soapy_fixture, device_configuration)
{
  config.args += ",rx_antenna=A,tx_antenna=B,rx_bandwidth=10e6,stream_latency=0";
  config.otw_format                                               = radio_configuration::over_the_wire_format::SC12;
  config.tx_streams.front().channels.front().freq.lo_frequency_Hz = 3.46e9;
  ASSERT_TRUE(create());

  EXPECT_EQ(state.antennas[SOAPY_SDR_RX], "A");
  EXPECT_EQ(state.antennas[SOAPY_SDR_TX], "B");
  EXPECT_EQ(state.bandwidths[SOAPY_SDR_RX], 10e6);
  EXPECT_EQ(state.bandwidths[SOAPY_SDR_TX], 20e6);
  EXPECT_EQ(state.freqs[SOAPY_SDR_RX], 3.45e9);
  EXPECT_EQ(state.freqs[SOAPY_SDR_TX], 3.46e9);
  EXPECT_EQ(state.bb_freqs[SOAPY_SDR_TX], -10e6);
  EXPECT_EQ(state.stream_args[SOAPY_SDR_RX].at("linkFormat"), SOAPY_SDR_CS12);
  EXPECT_EQ(state.stream_args[SOAPY_SDR_TX].at("latency"), "0");

  // Runtime control.
  auto* gain = radio->get_capabilities_registry().get<radio_tx_gain_control>();
  ASSERT_NE(gain, nullptr);
  EXPECT_TRUE(gain->set_tx_gain(0, 40));
  EXPECT_EQ(state.gains[SOAPY_SDR_TX], 40);
  EXPECT_FALSE(gain->set_tx_gain(0, 61));
  EXPECT_FALSE(gain->set_tx_gain(1, 40));
  auto* freq = radio->get_capabilities_registry().get<radio_rx_frequency_control>();
  ASSERT_NE(freq, nullptr);
  EXPECT_TRUE(freq->set_rx_freq(0, 2e9));
  EXPECT_FALSE(freq->set_rx_freq(0, 4e9));
}

TEST_F(radio_soapy_fixture, unsupported_configurations_fail)
{
  const radio_configuration::radio base = config;

  config.args = "driver=ocudu_missing";
  EXPECT_FALSE(create());

  config = base;
  config.rx_streams.front().channels.push_back(config.rx_streams.front().channels.front());
  EXPECT_FALSE(create());

  config                  = base;
  config.sampling_rate_Hz = 61.44e6;
  EXPECT_FALSE(create());

  config                                             = base;
  config.tx_streams.front().channels.front().gain_dB = 80;
  EXPECT_FALSE(create());

  config                                                              = base;
  config.tx_streams.front().channels.front().freq.center_frequency_Hz = 3.75e9;
  EXPECT_FALSE(create());

  config = base;
  config.args += ",rx_antenna=C";
  EXPECT_FALSE(create());

  config             = base;
  config.clock.clock = radio_configuration::clock_sources::source::EXTERNAL;
  EXPECT_FALSE(create());
  state.clock_sources = {"internal", "external"};
  EXPECT_TRUE(create());
  EXPECT_EQ(state.clock_source, "external");
  radio.reset();

  config            = base;
  state.srate_error = 1e-6;
  EXPECT_FALSE(create());

  state.srate_error = 0;
  state.full_scale  = 2047;
  EXPECT_FALSE(create());
}

} // namespace
