# Using SoapySDR radios

The `soapy` device driver connects the split 8 radio unit to SDR boards through
[SoapySDR](https://github.com/pothosware/SoapySDR). Its main target is the LimeSDR family.

| Radio | Status |
|---|---|
| LimeSDR Mini, `lime` driver | A phone registers with Open5GS and gets a data session (band n78, 20 MHz TDD) |
| LimeSDR Mini, `limesuiteng` driver | Not recommended: the unmodified driver loses samples, see [LimeSDR drivers](#limesdr-drivers) |
| Other LimeSDR boards | Not tested |
| Other SoapySDR devices | Not tested, see [Other radios](#other-radios) |

Transmit only in a shielded box, over cables with attenuators, or with a license for the frequency.

## Build

On Ubuntu 24.04 or newer, from the root of the repository:

```bash
sudo ./docker/scripts/install_dependencies.sh build
sudo apt-get update
sudo apt-get install libsoapysdr-dev soapysdr-tools soapysdr-module-lms7 limesuite-udev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc) --target gnb
```

The output of the first `cmake` command must contain `Found SoapySDR`. Otherwise, the build leaves the driver out.

`soapysdr-module-lms7` provides the `lime` driver for LimeSDR boards. Other radios need their own SoapySDR module.

## Check the radio

Connect the board to a USB 3 port and list the devices:

```bash
SoapySDRUtil --find="driver=lime"
SoapySDRUtil --probe="driver=lime"
```

The second command shows the antenna names, gains, frequencies and sampling rates that the board supports.

## Run the gNB

The gNB needs a 5G core, because the cell goes on air only after the core accepts the gNB. To use the Open5GS core of
this repository:

```bash
docker compose -f docker/docker-compose.yml up --build 5gc
```

Copy [the LimeSDR Mini example](../configs/gnb_rf_limesdr_mini_tdd_n78_20mhz.yml) and set the addresses of the core. For
the Open5GS container they are:

```yaml
cu_cp:
  amf:
    addrs: 10.53.1.2
    bind_addrs: 10.53.1.1
```

Then start the gNB. It needs real-time priority: without it, the radio loses samples. Run it as root, or give your user
an `rtprio` limit of 99 in `/etc/security/limits.d/` and log in again (`ulimit -r` shows the limit).

```bash
sudo ./build/apps/gnb/gnb -c my_gnb.yml
```

## Configuration

```yaml
ru_sdr:
  device_driver: soapy
  device_args: driver=lime,tx_antenna=BAND1,rx_antenna=LNAH,stream_latency=0
  srate: 23.04
  tx_gain: 60
  rx_gain: 40
```

`device_args` is a comma-separated list of `key=value` pairs:

| Argument | Meaning |
|---|---|
| `driver` | SoapySDR driver, for example `lime` |
| `tx_antenna`, `rx_antenna` | Antenna ports, with the names that `SoapySDRUtil --probe` shows |
| `tx_bandwidth`, `rx_bandwidth` | Analog filter bandwidth in Hz. It follows the sampling rate by default |
| `stream_<name>` | Option `<name>` of the SoapySDR stream. Keep `stream_latency=0` with the `lime` driver |
| any other | Passed to SoapySDR to select the device, for example `serial=...` |

### LimeSDR drivers

LimeSDR boards have two SoapySDR drivers. Use `lime` unless you have a reason not to.

| | `lime` (LimeSuite) | `limesuiteng` (LimeSuiteNG) |
|---|---|---|
| Installation | Package `soapysdr-module-lms7` | Built from [source](https://github.com/myriadrf/LimeSuiteNG) |
| Transmit antennas | `BAND1`, `BAND2` | `Band1`, `Band2` |
| Receive antennas | `LNAH`, `LNAW` | `LNAH`, `LNAW` |
| Stream arguments | `stream_latency=0` | None |
| Reception at 23.04 MS/s | No loss in a 12 s receive test | About 80 to 200 gaps in 5 to 12 s |
| Tested with a phone | Yes | No |

The results are for a LimeSDR Mini and commit `8c0da66` of LimeSuiteNG. That version groups too few packets in each USB
transfer, and its SoapySDR driver has no option to change it. With a modified driver that uses 4 packets per transfer,
reception had no gaps.

With `limesuiteng`, avoid a `srate` of 11.52: the measured rate was 0.9% too low.

To build LimeSuiteNG without its GUI and PCIe kernel driver:

```bash
sudo apt-get install git libusb-1.0-0-dev
git clone https://github.com/myriadrf/LimeSuiteNG
cd LimeSuiteNG
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_GUI=OFF -DBUILD_DRIVERS=OFF
cmake --build build -j$(nproc)
sudo cmake --install build && sudo ldconfig
SoapySDRUtil --find="driver=limesuiteng"
```

### LimeSDR examples

Above 2 GHz, for example in band n78:

```yaml
  device_args: driver=lime,tx_antenna=BAND1,rx_antenna=LNAH,stream_latency=0
```

Below 2 GHz:

```yaml
  device_args: driver=lime,tx_antenna=BAND2,rx_antenna=LNAW,stream_latency=0
```

With the LimeSuiteNG driver:

```yaml
  device_args: driver=limesuiteng,tx_antenna=Band1,rx_antenna=LNAH
```

An FDD cell in band n1 with 10 MHz:

```yaml
ru_sdr:
  device_driver: soapy
  device_args: driver=lime,tx_antenna=BAND1,rx_antenna=LNAH,stream_latency=0
  srate: 23.04
  tx_gain: 60
  rx_gain: 40

cell_cfg:
  dl_arfcn: 428000
  band: 1
  channel_bandwidth_MHz: 10
  common_scs: 15
  plmn: "00101"
  tac: 7
  pci: 1
```

### Other radios

Set `driver` and the antennas to the values that `SoapySDRUtil --find` and `--probe` show. The radio must transmit and
receive at the same time, and its SoapySDR module must support receive timestamps and timed transmissions.

### Limitations

- One cell per gNB.
- Continuous transmission only.
- No start time, no GPSDO clock and no external time synchronization.
- No `sc8` over-the-wire format.

## Troubleshooting

| Symptom | Check |
|---|---|
| The gNB rejects the `soapy` driver | SoapySDR was not found during the build |
| The device does not open | `SoapySDRUtil --find` lists it, and no other program uses it |
| The core refuses the gNB | The PLMN and the TAC are the same in the gNB and in the core |
| Many `Real-time failure in RF` warnings | `ulimit -r` is 99, the CPU uses the performance governor, and the board is on a USB 3 port |
| No signal on a spectrum analyzer | The gNB is connected to the core. An idle cell sends short bursts: use max hold |
| Weak signal | The antenna connectors are tight. Increase `tx_gain`: 40 dB was too low in tests with the LimeSDR Mini |
| The phone does not connect | It allows 5G standalone for the PLMN of its SIM. Some phones allow it for few networks only |
| The core rejects the phone | The core has the IMSI, key and OPc of the SIM. Restart the phone after a rejection |

The gNB log reports lost samples as `Real-time failure in RF: overflow`, and transmissions that reached the radio too
late as `Real-time failure in RF: late`. A few of them do not prevent a connection: a test run of 3 minutes, in which a
phone registered, had 22 overflow and 7 late warnings.
