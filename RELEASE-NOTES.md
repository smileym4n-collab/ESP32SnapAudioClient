# Release Notes - ESP32 Audio Client v2.4.0

## [Unreleased] — TPA3126 + PCM5122 board (`tpa3126` branch)

Dedicated build for the TPA3126 active-speaker PCB. This build is not compatible with the earlier bench wiring, because GPIO23 is now the amplifier MUTE line. `/api/status` reports `"hardware": "tpa3126"`. The pin map, sequencing and bring-up checklist are in [docs/tpa3126-board.md](docs/tpa3126-board.md).

- New pins: PCM5122 SCL GPIO19 and XSMT GPIO18; TPA3126 SDZ GPIO27, MUTE GPIO23 and FAULTZ GPIO35; PVDD sense GPIO36; volume pot GPIO34; mode button GPIO22.
- Startup order: muted DAC with valid I2S, then XSMT released, then SDZ enabled, then a 60 ms wait, then MUTE released and a 20 ms master ramp. On restart the order reverses. A FAULTZ fault mutes and shuts the amplifier down and stays latched until `amp clear`.
- API additions: `hardware`, `supply.voltage`, `amplifier.state` / `amplifier.fault` and `capabilities.supply_telemetry`.
- Not hardware-verified. `VERSION` stays `2.4.0`; no tag or push.
- DSP engine shared with ESP32BTAudioClient: `rew` default preset (3500 Hz LR4, 75 Hz BW4 woofer subsonic, 0.04167 ms tweeter delay) and `original` preset (2400 Hz LR4). Per-branch HPF/LPF, 8 PEQ bands, automatic headroom, `dsp preset`, `delayus` and `defaults all`. Saved settings move to schema 2 (612 bytes); a schema-1 save is migrated into `original`. The `rew` values come from a different board and tweeter; re-measure with REW here.
- DSP enhancement stages per preset: loudness compensation following the pot (`dsp loud`), virtual bass (`dsp vbass`) and a look-ahead limiter (`dsp limit`, on at 0 dBFS). Loudness and virtual bass default to off. `dsp load` reports average DSP load. Settings move to schema 3 (724 bytes); schema-1 and schema-2 saves migrate. `dsp bench` measures the DSP cost without audio. The limiter's look-ahead uses a sliding-maximum queue, which fixes a task-watchdog reboot during Bluetooth playback. Snapcast no longer starves Wi-Fi of internal RAM: allocations of 256 bytes or more go to PSRAM. `dsp load` shows free internal RAM and main-loop timing. The volume pot ignores single-sample dropouts, and Wi-Fi retries a refused start-up attempt within seconds. Snapcast playback no longer overloads core 1: the PSRAM cache workaround flags (not needed on this revision-3 ESP32) and `-Os` are gone, and the resampler is off. FLAC streams are supported alongside Opus, chosen automatically from the Snapserver codec. OTA uploads no longer hang, and the pot responds in about 0.1 s over a -45 dB to 0 dB range. The 0.85 Snapcast output trim is gone (+1.4 dB), and `dsp load` shows the output peak in dBFS. The Snapcast queue starts and refills on queued time rather than bytes (2 s cushion), which removes the small FLAC dropouts; `dsp load` reports I2S underruns and queue depth. Serial commands are whole lines acted on at Enter, so a mistyped DSP line can no longer reboot the board into the other mode. The same firmware also builds for the CoolCube LM1875 PCB (`pio run -e coolcube-lm1875`); a DSP tuning saved by the older firmware is converted into the active `original` preset. In Wi-Fi mode a web DSP console at `http://<client-ip>:8080/dsp` (and `POST /api/dsp`) runs the same DSP commands as the serial console, so EQ can be changed with the board closed up.

- The PCM5122 is controlled by a software I2C master at 50 kHz, with recovery, retries and detailed failure logging. New diagnostics: `dsp scan`, `dsp i2ctest` and `dsp dac init`.
- Bench, 2026-11-10: after the U2 joints were reflowed and cleaned, the DAC configured at boot (`0x4C`, PLL on, power state 5 run). The amplifier went `dac-released` → `enabled-muted` → `playing` with no fault. Real drivers, scope timing and fault injection are still pending.

Validation: `pio run` passed and `python3 scripts/test_dsp.py` passed. Built firmware image: `2088272` bytes. Linked flash usage: `2081701` / `6553600` bytes. Static RAM: `75576` / `327680` bytes.

Manual checklist: the full checklist is in [docs/tpa3126-board.md](docs/tpa3126-board.md). Verify the safe boot state, the SDZ→MUTE timing on a scope, PCM5122 run state, pot calibration, LED polarity, pop-free mode-switch and OTA restarts, and fault latching with `amp clear`.

## [Unreleased] — Mission 730 bench DSP

The volume-pot wiper is mapped to GPIO35 (ADC1). It now owns the
common DSP master level; the provisional raw range remains 0–4095 until measured
on the bench. The serial terminal prints a throttled `[dsp-pot]` line when the
control moves, showing raw and filtered ADC readings, position percentage and
the resulting master gain.

The serial shell now provides `dsp dac`, which performs PCM5122 register readback over I2C and reports configured mute/format/volume values together with the chip's clock, analogue-mute, XSMUTE, short-detect, boot and power-state monitors.

The PCM5122 is now explicitly configured for software-controlled three-wire I2S. BCK is selected as the PLL reference and the TI-recommended ratio-32 PLL plus DSP, DAC, negative-charge-pump and OSR dividers are programmed for both 44.1 and 48 kHz. Clock-configuration register readback was added to `dsp dac`.

Live verification on 2026-09-15 confirmed the programmed clock values read back correctly during 48-kHz playback. The PLL locked, the active clock-error flag cleared and the DAC advanced from power state 1 (waiting for charge-pump voltage valid) to power state 5 (run). The analogue-mute monitor still read muted pending confirmation at the physical outputs.

Snapclient stall recovery now distinguishes an actual stuck output from the intentional wait for initial-buffer or rebuffer thresholds. This prevents Spotify stream startup pauses from being misclassified as a stall and triggering a software reset.

Snapclient's dependency patch now also bounds the wait for a partially delivered TCP message body. If Snapserver closes mid-message, the ESP32 abandons the stale socket after at most five seconds and reconnects; previously the receive task waited forever while I2S continued clocking silence.

PCM5122 wiring is now configured: SDA GPIO21, SCL GPIO22, 7-bit address 0x4C with both ADR straps low. The unused INA236 monitor is disabled to release GPIO21. DAC initialization logs successful I2C acknowledgements or holds output at zero on failure. On 2026-09-15, live write/readback verified bidirectional ESP32 communication during playback. The DAC detected a 32-BCK frame and valid sample-rate/BCK clocks, but remained in power state 1 (waiting for charge-pump voltage valid) with both analogue outputs hardware-muted; check CPVDD, the CAPP-CAPM flying capacitor and VNEG decoupling before acoustic testing.

Serial-monitor usability: project monitor settings now enable local echo, send-on-Enter and LF endings, with DTR/RTS deasserted. Restart the monitor to apply; no firmware reflash is required.

Bench follow-up: the first flashed DSP build rebooted because Snapcast task creation failed with only 8104 bytes of free heap and a 3828-byte largest DMA/internal block. The DSP workspace now allocates 11788 bytes explicitly in PSRAM once at startup, leaving only 884 bytes of engine state internally. Allocation failure forces silence; zero-delay programme playback bypasses external sample storage. Task stacks and DMA settings remain unchanged. The INA236-not-found warning is separate. On 2026-09-14, serial inspection of the corrected board confirmed `[snapclient] running` and a responsive DSP shell, without the prior task-allocation failure. Streaming verification remains pending: the inspected DSP had processed no PCM blocks.

The working tree adds a two-way active crossover and is intentionally not release-ready until scope and streaming soak tests are complete. `VERSION` stays `2.4.0`; no tag or push is part of this bench change.

- LR4 at 2400 Hz by default, actual-rate coefficients, six PEQs per semantic HIGH/LOW channel, independent trims/mutes/polarity/0–10 ms delay, and persistent output mapping (HIGH=LEFT by default).
- Existing Snapcast L/R source selection remains before DSP; Bluetooth always averages L/R. Existing companion API and task/core/DMA configuration are retained.
- Existing serial dispatcher accepts `dsp` commands; Preferences saves only on `dsp save`. Tone is off at boot and never stored.
- PCM5122 SDA/SCL are GPIO21/22 at address 0x4C. The pot wiper is GPIO35; while enabled, it owns master volume and `dsp master` is unavailable.
- Complete command reference, implementation boundaries and manual checks: [speaker DSP guide](docs/speaker-dsp.md).

Validation: `pio run` passed; `python3 scripts/test_dsp.py` passed with address/undefined-behaviour sanitizers. Tests cover filter math, routing, update publication, invalid settings, and mocked NVS restore/tone exclusion. The original build was flashed and failed on-board task allocation as recorded above. Corrected-board startup and shell response were verified on 2026-09-14; acoustic, actual NVS save/restore, CPU-load and dropout testing remain pending. Existing dependency `htons`/`ntohs` redefinition warnings remain.

Final unreleased build measurements:

- Built firmware image: `2069808` bytes.
- Linked flash usage: `2063229` bytes / `6553600`.
- Static RAM: `73104` bytes / `327680` (excludes dynamic DMA/codec buffers and task stacks).
- DSP Engine: `884` internal static bytes; workspace: `11788` bytes allocated once in PSRAM; Config: `232` bytes.

Manual bench checklist: confirm zero/ramped startup and DAC fault handling; verify 100 Hz / 10 kHz routing and 2.4 kHz half-amplitude/phase; exercise mapping/mutes/trims/polarity/delay and the pot; verify existing Snapcast L/R selection and Bluetooth averaging; save/reboot and confirm tone remains off; soak both sources with all PEQs enabled, inspect clip/block-time status, and test OTA/restart fades. Full steps are in the guide. Do not fit LM1875s before validating the two input pads.

---

The sections below describe the previously released v2.4.0 firmware.

Release date: 2026-07-22

Target hardware:

- ESP32-WROVER-IE-N16R8
- 16 MB flash / 8 MB PSRAM
- External I2S DAC
- INA236 power monitor with `20 mΩ` shunt
- Opus Snapserver stream

## [2.4.0]

- Replaced the GPIO34 resistor-divider/ADC battery measurement with an INA236 on I2C (`SDA GPIO21`, `SCL GPIO19`).
- Added pack current and power telemetry while retaining the existing 4S voltage-to-percentage lookup curve.
- Added `battery.current` in amperes, `battery.power` in watts, and `capabilities.battery_telemetry: true` to `GET /api/status`.
- Detects all INA236A and INA236B A0 address combinations and verifies the TI manufacturer and INA236 device IDs before reporting data.
- Configured the `20 mΩ` shunt for a ±4.096 A current range with 64-sample hardware averaging.

## Summary

This minor release updates the firmware for the revised battery-power hardware.
Companion apps can now show pack voltage, estimated 4S charge percentage,
signed current draw, and power usage from the local status API. Existing
`battery.voltage`, `battery.percent`, and mains-mode hiding behavior remain
compatible.

Current is positive when load current flows from the INA236 `IN+` side toward
`IN-`. With the configured `20 mΩ` shunt and ±81.92 mV INA236 range, measurable
current is approximately ±4.096 A.

Bluetooth output and OTA upload behavior are unchanged.

## Snapserver Profile

Use a 44.1 kHz stereo PCM FIFO input from librespot, encoded as Opus for
transport. Keep a generous `buffer` - it is the master jitter cushion:

```ini
[stream]
buffer = 2000
source = pipe:///tmp/snapfifo_spotify?name=Spotify&sampleformat=44100:16:2&codec=opus&chunk_ms=20
```

Restart Snapserver after changing the config:

```bash
sudo systemctl restart snapserver
```

## Firmware Version

- Previous version: `2.2.1`
- New version: `2.4.0`

Visible firmware version fields:

- `project`: `ESP32 Audio Client`
- `version`: `2.4.0`
- `firmwareVersion`: `2.4.0`

## Build Notes

Build command:

```bash
pio run -e esp32-wrover-ie-n16r8
```

The build uses PlatformIO's `default_16MB.csv` partition table, which provides two OTA app slots.

- App slot size: `6553600` bytes
- Released v2.4.0 firmware image: `2034880` bytes (unreleased working-tree image is reported above)

## Manual Test Checklist

- Flash `2.4.0` by USB or OTA from an OTA-capable build.
- Confirm the boot log reports `[version] 2.4.0` and detects an INA236 address on SDA `GPIO21` / SCL `GPIO19` with a `0.020 ohm` shunt.
- Confirm `GET /api/status` reports `firmwareVersion` as `2.4.0` and `capabilities.battery_telemetry: true`.
- With `power_source` set to `battery`, confirm `battery.available: true` and plausible `voltage`, `percent`, `current`, and `power` values.
- Apply a known load and verify positive current flows from INA236 `IN+` toward `IN-`; compare current and power against a reference meter.
- Remove or disconnect the INA236 and confirm `battery.available: false` without affecting audio or the rest of the control API.
- Set `power_source` to `mains` and confirm battery telemetry is suppressed with `battery.available: false`.
- Confirm the low-battery LED still activates at or below 20% based on the INA236 pack voltage.
- Confirm Snapclient playback and channel routing continue normally.
- **OTA while playing:** start an OTA from the companion app with music playing and confirm the audio fades out cleanly, the update completes, and playback resumes on the new firmware after reboot.
- Confirm Bluetooth mode still plays normally and is unchanged.
