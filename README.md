# ESP32 Audio Client

> **Two boards:** the default build (`pio run`) is for the TPA3126 + PCM5122 active-speaker PCB; `pio run -e coolcube-lm1875` builds the same firmware for the CoolCube LM1875 PCB (pin map under [CoolCube LM1875 PCB](#coolcube-lm1875-pcb)).
>
> **TPA3126 board:** dedicated firmware for the TPA3126 + PCM5122 active-speaker PCB. It is not compatible with the earlier bench wiring (GPIO23 is now amplifier MUTE). Pin map below; bring-up procedure in [docs/tpa3126-board.md](docs/tpa3126-board.md).


> Unreleased working-tree addition: [EQ/DSP operator guide](docs/eq-dsp-operator-guide.md) and [Mission 730 active speaker DSP implementation notes](docs/speaker-dsp.md). Read the GPIO placeholders, changed physical HIGH/LOW outputs, command reference and scope procedure before using populated amplifiers. This bench implementation keeps `VERSION` at `2.4.0` pending hardware verification.

Firmware that turns an **ESP32-WROVER** + external I2S DAC into a dual-mode audio
receiver:

- a **synchronized Snapcast speaker** (multi-room audio over Wi-Fi, FLAC or Opus transport), or
- a **standalone Bluetooth speaker** (A2DP sink).

It boots into Snapcast mode and you flip to Bluetooth (and back) with a single
button press. Both modes share the same I2S DAC output path.

Version: **2.4.0**

## Features

- **Two modes, one device** — Snapcast client over Wi-Fi, or Bluetooth A2DP sink.
- **FLAC or Opus Snapcast transport** — chosen automatically from the stream's
  codec. FLAC is lossless and lighter to decode; Opus uses about a sixth of the
  bandwidth for weaker Wi-Fi.
- **Channel routing** — play `stereo`, or fold `left`/`right` to both DAC channels
  (great for using one board as a mono left or right speaker in a stereo pair).
- **Companion-app HTTP API** — a small local API on port `8080` for controls
  Snapserver doesn't expose (channel routing, power source, Bluetooth name, OTA).
- **OTA firmware updates** — push a new build over the local network; audio fades
  out and the pipeline quiesces first so the update lands reliably.
- **Battery monitoring** — INA236 pack voltage, 4S percentage, current, and power.
- **Status LEDs** — separate Wi-Fi, Bluetooth, and low-battery indicators.

## Target hardware

- Module: **ESP32-WROVER-IE-N16R8** (16 MB flash / 8 MB PSRAM, external antenna)
- Audio output: an **external I2S DAC** (e.g. a PCM5102-style module)
- The on-chip DAC is not used.

PSRAM is required — it backs the larger audio buffers used for Wi-Fi jitter
resistance.

## Pin map

All hardware assignments live in [board_config.h](include/board_config.h).

TPA3126 + PCM5122 PCB (KiCad `Kicadprojects/TPA3126`, schematic 2026-10-23):

| Function | GPIO | Notes |
| --- | --- | --- |
| PCM5122 BCK | `GPIO26` | 22R series |
| PCM5122 LRCK | `GPIO25` | 22R series |
| PCM5122 DIN | `GPIO13` | 22R series |
| PCM5122 SDA | `GPIO21` | 4k7 pull-up, address `0x4C` |
| PCM5122 SCL | `GPIO19` | 4k7 pull-up |
| PCM5122 XSMT | `GPIO18` | 10k pull-down; HIGH releases the DAC hardware mute |
| TPA3126 SDZ | `GPIO27` | 100k pull-down; HIGH enables the amplifier |
| TPA3126 MUTE | `GPIO23` | 100k pull-up; HIGH = mute, LOW = play |
| TPA3126 FAULTZ | `GPIO35` | Open drain, 100k pull-up; LOW = fault |
| PVDD sense | `GPIO36` | PVDD / 11 (R27 100k / R28 10k) |
| Volume pot wiper | `GPIO34` | J2 pin 3; ~2.27 V full travel, open wiper = mute |
| Mode button | `GPIO22` | J2 pin 2 to GND, 10k pull-up |
| Wi-Fi LED | `GPIO32` | J2 pin 8 via 1k; assumed active-high |
| Bluetooth LED | `GPIO33` | J2 pin 6 via 1k; assumed active-high |

No MCLK line is used: PCM5122 SCK is grounded and its PLL runs from BCK.
PCM5122 left drives the tweeter (J17) and right drives the woofer (J16); the DSP
default HIGH = LEFT matches this. The DSP boots the `rew` preset (3500 Hz LR4,
75 Hz woofer subsonic, 2-sample tweeter delay); see the
[EQ/DSP operator guide](docs/eq-dsp-operator-guide.md). The INA236 and low-battery LED are not fitted.
If the front-panel LEDs are common-anode, set the `*_ACTIVE_HIGH` flags in
`board_config.h` to `false`.

### CoolCube LM1875 PCB

Build with `pio run -e coolcube-lm1875` (adds `-DBOARD_COOLCUBE_LM1875`). The pins
are the ones the original `main` firmware used on this board:

| Function | GPIO | Notes |
| --- | --- | --- |
| PCM5122 BCK / LRCK / DIN | `GPIO26` / `GPIO25` / `GPIO13` | No MCLK |
| PCM5122 SDA / SCL | `GPIO21` / `GPIO22` | Address `0x4C` |
| Volume pot wiper | `GPIO35` | Provisional endpoints 0..4095, -60 dB to 0 dB |
| Mode button | `GPIO34` | J4 pin 6 to GND, R47 10k pull-up (IO34 has no internal pulls) |
| Wi-Fi / Bluetooth / low-battery LEDs | `GPIO32` / `GPIO33` / `GPIO14` | Common-anode, active low |

The LM1875s have no shutdown, mute or fault lines and there is no XSMT or supply
sense, so `amp` reports those as `n/a`. A DSP tuning saved by the older firmware
(one crossover and 6 PEQ bands per output) is converted on first boot into the
`original` preset, which stays active; `rew` holds the TPA3126 defaults. The fitted
module is an ESP32-D0WD-V3 (revision v3.1), so this env drops the PSRAM cache
workaround, as on the TPA3126 board.

## Quick start

1. Copy the secrets template and add your Wi-Fi credentials:

   ```bash
   cp include/secrets.example.h include/secrets.h
   # edit include/secrets.h — it is gitignored, keep it local
   ```

2. Build, flash, and watch the serial log:

   ```bash
   pio run
   pio run -t upload
   pio device monitor -b 115200
   ```

3. Point the device at your Snapserver by editing `snapServerIp()` in
   [snapclient_config.h](include/snapclient_config.h), and set up a FLAC or Opus
   stream on the server — see [docs/snapserver.md](docs/snapserver.md).

The build uses PlatformIO's `default_16MB.csv` partition table, which provides
two OTA app slots.

## How it works

### Snapclient mode (default)

Cold boot always starts here. The device joins Wi-Fi as a station, connects to
Snapserver, decodes the FLAC (44.1 kHz) or Opus (48 kHz) stream to PCM, and
plays it through the I2S DAC. A deep compressed buffer absorbs Wi-Fi jitter, and the local control API
comes up on port `8080`.

Expected Snapserver stream: `codec=flac` (or `opus`), `sampleformat=44100:16:2`. See
[docs/snapserver.md](docs/snapserver.md) for a worked example and the recommended
`buffer` setting.

### Bluetooth mode

Entered after a mode-button press and reboot. Wi-Fi is disabled and the device
becomes a Bluetooth A2DP sink, advertising as `CoolCube` by default, writing
received audio to the same I2S DAC. Bluetooth mode is a simple connect-and-play
stereo receiver and does not use the control API or channel routing.

### Switching modes

The mode button is a runtime toggle, not a boot selector:

- power-up / cold boot → **Snapclient mode**
- press while running → store the other mode, reboot into it

During bring-up you can also switch from the serial monitor: send `b` for
Bluetooth, `s` for Snapclient, `t` to toggle, or `?` for help.

### Status LEDs

- **Snapclient:** Wi-Fi LED blinks while connecting, solid once connected.
- **Bluetooth:** BT LED blinks while waiting for a source, solid once connected.
- **Low battery:** the red LED alternates with the active-mode LED once per second
  when running on battery at or below 20%.

## Companion-app control API

Snapclient mode exposes a local HTTP API on port `8080`:

- `GET /api/status` — firmware identity, mode, power source, channel mode,
  battery, and capabilities.
- `POST /api/channel-mode` — `{"channel_mode":"stereo"|"left"|"right"}`.
- `POST /api/power-source` — `{"power_source":"battery"|"mains"}`.
- `POST /api/bluetooth-name` — `{"bluetooth_name":"CoolCube Kitchen"}`.
- `POST /api/firmware` — raw `.bin` app image for OTA update.

Channel mode and power source are saved in flash and restored on later boots.
The Bluetooth name is saved and applied the next time the device boots into
Bluetooth mode.

See [API.md](API.md) for the compact reference and
[docs/control-api.md](docs/control-api.md) for full request/response examples.

OTA updates are intended for trusted local-network use. First-time setup,
partition-table changes, and recovery from a broken Wi-Fi config still require a
USB flash.

## Battery monitor

The board reads pack voltage, current draw, and power from an INA236 over I2C,
then applies the existing 4S lithium voltage-to-percentage curve. Wire SDA to
`GPIO21` and SCL to `GPIO19`; the firmware detects all INA236A and INA236B A0
address combinations. The configured `20 mΩ` shunt and ±81.92 mV measurement
range support approximately ±4.096 A. Current is positive when the load draws
from INA236 `IN+` toward `IN-`.

`GET /api/status` reports volts, amps, watts, and estimated percentage. Set the
power source to `mains` to hide battery telemetry in companion apps. Hardware
pins and measurement constants are in [board_config.h](include/board_config.h)
and [snapclient_config.h](include/snapclient_config.h).

## Configuration files

| File | Purpose |
| --- | --- |
| [include/secrets.example.h](include/secrets.example.h) | Template for your local `include/secrets.h` Wi-Fi credentials |
| [include/board_config.h](include/board_config.h) | Hardware pin assignments and LED/battery options |
| [include/snapclient_config.h](include/snapclient_config.h) | Snapserver address, audio format, buffering and runtime tuning |

## Documentation

- [docs/snapserver.md](docs/snapserver.md) — Snapserver stream setup
- [docs/control-api.md](docs/control-api.md) — full companion-app API reference
- [API.md](API.md) — compact API reference
- [CHANGELOG.md](CHANGELOG.md) — versioned change history
- [RELEASE-NOTES.md](RELEASE-NOTES.md) — current release notes

## Limitations

- Mode changes happen by software reboot; only one audio mode is active per boot.
- Bluetooth mode does not talk to Snapserver and ignores channel routing.
- Snapclient mode depends on Wi-Fi; keep the ESP32 on strong 2.4 GHz signal and,
  where possible, the Snapserver on wired Ethernet.
