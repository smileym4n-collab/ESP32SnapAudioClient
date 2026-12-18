# CHANGELOG

## [Unreleased]

- CoolCube LM1875 build: the mode button is on GPIO34 (net `/BTN`, R47 10k pull-up), not GPIO23, which is unconnected on that board, so the button did nothing.
- Added a web DSP console for changing EQ without the serial header (Snapclient/Wi-Fi mode only): `GET /dsp` (also `/`) serves a small self-contained page, and `POST /api/dsp` runs serial-console DSP commands from a plain-text body, one per line (`dsp` prefix optional, `#` lines skipped, up to 64 lines). The reply is the console text, also echoed on serial. DSP messages now go through a `Print` target, so `dsp_control::command(line, copy)` can capture a command's replies. Saved settings still apply in both modes.
- Added a CoolCube LM1875 build of the same firmware (`pio run -e coolcube-lm1875`, `-DBOARD_COOLCUBE_LM1875`), with the pins of the original `main` firmware on that board: PCM5122 on SDA 21 / SCL 22, pot on GPIO35, button on GPIO23, common-anode LEDs on GPIO32/33/14. It brings FLAC playback, the Snapcast queue and RAM fixes, the whole-line serial console and the shared DSP engine to that board. Amplifier control and supply sense skip pins a board does not have (`-1`), so on the CoolCube the output opens as soon as valid I2S is running. The fitted module is an ESP32-D0WD-V3 (revision v3.1), so the PSRAM cache workaround is off, as on the TPA3126 board.
- Shared DSP engine: a schema-1 save (from the older firmware) now converts into the `original` preset and makes it active, so a firmware update keeps the speaker's existing crossover and EQ instead of switching to `rew`.
- `tpa3126` branch: added switchable, tuneable enhancement stages to each preset (shared engine with ESP32BTAudioClient): loudness compensation that follows the master/pot level (`dsp loud`), psychoacoustic virtual bass using 2nd/3rd harmonic synthesis (`dsp vbass`), and a 32-sample look-ahead limiter on both outputs with shared gain (`dsp limit`, on at 0 dBFS by default). Loudness and virtual bass default to off.
- Added `dsp load` and average DSP load reporting in `dsp status`; the limiter's largest gain reduction is also shown.
- Fixed a task-watchdog reboot about 5 s after Bluetooth playback started. The limiter scanned its 32-sample look-ahead window with `fmaxf` (a library call on the ESP32) for every sample, which starved the core 0 idle task, as the DSP runs inside the A2DP callback there. It now uses a sliding-maximum queue with plain comparisons, and the biquad step is inlined. Output matches the previous limiter within 1 LSB. Measured with the `rew` preset at 48 kHz: 16.7 % of one core with the limiter, 25.2 % with every stage on.
- Added `dsp bench`: offline cost of the active preset and of each enhancement stage, without audio playing.
- Fixed Wi-Fi dropping out during Snapcast playback: internal RAM ran down to 16 bytes free, so the Wi-Fi stack silently dropped packets while still reporting a connection. The PSRAM allocation threshold (`PSRAM_ALLOC_THRESHOLD_BYTES`) drops from 4096 to 256 bytes, so Snapclient chunks, strings and HTTP buffers no longer compete with Wi-Fi for internal RAM. The DSP mailbox (the next prepared settings bank, 668 bytes) moved into the PSRAM workspace, and the 724-byte NVS read buffer is now freed after boot.
- `dsp status` and `dsp load` report free internal RAM (current, minimum since boot, largest block) and the main-loop timing (average period and longest gap).
- Volume pot: a median of the last three readings rejects single-sample wiper dropouts to 0, which made the level jump. A disconnected wiper still mutes.
- Wi-Fi start-up: a refused attempt (`WL_CONNECT_FAILED`, often a router still holding the previous association after a power cut) now restarts after 3 s instead of waiting out the 20 s timeout, and the start-up retry interval drops from 30 s to 5 s.
- Fixed Snapcast glitches, static, a laggy pot and a main loop that froze during playback (no pot, no amplifier unmute, no serial or HTTP API). The Snapclient output task (Opus decode + DSP + I2S, priority 4) shares core 1 with the main loop (priority 1) and only sleeps when I2S is full; it was using 95-100 % of core 1, of which Opus decode was ~78 %. Causes and fixes:
  - The build applied the PSRAM cache-bug workaround (`-mfix-esp32-psram-cache-issue`, `memw` strategy), which adds a memory barrier after stores in all compiled code. The fitted module is an ESP32-D0WD-V3 (revision 3), which does not need it; the flags are now removed in `platformio.ini`. Do not flash this build onto revision 0/1 modules. The boot log now prints the chip model and revision.
  - The framework's `-Os` came after the project's `-O2`, so everything (libopus and the DSP) was size-optimised; `-Os` is now unflagged.
  - The Snapclient resampler is off (`SNAPCLIENT_USE_RESAMPLER`); the queue's rebuffer/overflow handling absorbs clock drift. Multi-room sync can drift without it.
  - If the main loop has not advanced for 20 ms, the output task yields 1 ms per chunk, so the pot, amplifier sequencing and the API keep running under overload.
  - Measured with Opus at 48 kHz: core 1 idle went from 2 % to 14 %. With FLAC at 44.1 kHz: 42 % idle, DSP 10.8 %.
- Added FLAC playback: the Snapcast decoder now picks Opus or FLAC per stream from the Snapserver codec header (`SnapStreamDecoder`, FLAC via libfoxenflac). `scripts/patch_snapclient_version.py` makes the Snapclient library forward the FLAC codec header (`fLaC` + STREAMINFO) to the decoder; upstream left that write commented out. The Snapcast queue in PSRAM grows from 128 KB to 512 KB, since FLAC arrives at ~110 KB/s.
- Fixed OTA uploads hanging after "snap loop task stopped": the library suspends the output task wherever it is, often inside `i2s_write` holding the I2S driver lock, and the restart mute then blocked on that lock. The output task now finishes its chunk and parks before it is suspended.
- Volume pot response: smoothing coefficient 0.15 to 0.35 per 20 ms (settles in ~140 ms), and the Snapcast I2S DMA buffers drop from 24 to 12 x 1024 bytes (128 ms to 64 ms of output latency; also frees 12 KB of internal RAM).
- Fixed small Snapcast dropouts with FLAC. The queue's start and refill thresholds were byte counts tuned for Opus: they gave FLAC a 0.24 s cushion, so it fell into a refill loop at start-up, and FLAC's byte rate collapses in quiet passages (one refill waited 8 s for bytes). The thresholds are now amounts of queued audio, measured as queued chunks times the chunk length estimated from the arrival rate (`SNAP_OUTPUT_ACTIVATION_MS` 2000, refill below 250 ms until 1500 ms). A 2 s cushion rides out the ~0.5 s upstream stalls seen from Spotify/Snapserver. Refill start/end is now always logged, as is the queue running empty while playing.
- `dsp load` adds the longest gap between I2S writes against what the DMA buffers hold, an underrun count, and the Snapclient queue state (queued ms, chunk length).
- Volume and level: removed the Snapclient 0.85 output trim (+1.4 dB; it sat after the decoder, so it never prevented decoder clipping, and the DSP limiter now catches overs). The pot maps -45 dB to 0 dB (was -60 dB), its top endpoint is the measured 2680 (was 2700), its smoothing is 0.5 per 20 ms (~80 ms), and the Snapcast I2S DMA buffers drop to 8 x 1024 bytes (43-46 ms). Measured with the pot at -30.3 dB: output peak -30.7 dBFS, so the source arrives near full scale and the digital chain reaches 0 dBFS at full pot. Beyond that the limit is analog: TPA3126 at 20 dB gain (GAIN/SLV 5.6 kOhm to GND, master) and 14.4 V PVDD, about 20 W into 4 Ohm.
- `dsp load` reports the output peak in dBFS since the previous report (shared engine `takeOutputPeak()`).
- Serial console: every command is now a whole line, acted on at Enter. Previously any character outside a `dsp`/`amp` line was a one-key mode command, so a mistyped line such as `sp low peq ...` was read as `s`, `b`, `t` keys and could reboot the board into the other mode. Unknown lines are now reported and change nothing. Mode commands are `b`, `s`, `t`, `?` (or `bluetooth`, `snapclient`, `toggle`, `help`) followed by Enter.
- Added a main-loop stall reporter (`loop_watch`): if the loop does not advance for 2 s it prints `[loop] stalled N ms in <step>` with each task's share of core 1 from a 1 kHz sampler. `dsp load` also prints the core-1 shares and the output-chain timing (decode, output, I2S).
- DSP settings are now schema 3 (724 bytes). Schema-2 saves keep their tuning and get enhancement defaults; schema-1 migration is unchanged. Migration moved into the shared engine (`audio_dsp::loadStore`).

- `tpa3126` branch: ported the DSP engine from ESP32BTAudioClient. The default is now the `rew` preset: 3500 Hz LR4 crossover, 75 Hz BW4 woofer subsonic high-pass and a 0.04167 ms (2-sample) tweeter delay. The earlier 2400 Hz LR4 tuning is kept as the `original` preset; `dsp preset rew|original` switches between them with a fade.
- Added independent per-branch high-pass and low-pass filters (`dsp high|low hpf|lpf <Hz> [lr2|bw2|lr4|bw4]`, `off`), `dsp <output> delayus <µs>`, `dsp defaults all` and eight PEQ slots per branch (was six).
- Added automatic headroom: a common input attenuation equal to the largest steady-state boost of either branch.
- DSP settings are now schema 2 (612 bytes, both presets). A saved schema-1 configuration is migrated into the `original` preset.

- `tpa3126` branch: the PCM5122 now uses a software open-drain I2C master (`soft_i2c`, 50 kHz) with bus recovery, per-ACK checks and three retries per write. On this PCB the ESP32 I2C peripheral timed out on data transfers and then held the bus itself. DAC setup failures now report the register, the I2C error and the byte/bit/line state.
- Added `dsp scan`, `dsp i2ctest` and `dsp dac init` serial diagnostics for PCM5122 bus bring-up.
- Bench (2026-11-10): after reflowing and cleaning U2, the PCM5122 configured at boot and the amplifier sequenced to `playing` with no fault. Documented the board power-up order and the SCL/I2S routing proximity in `docs/tpa3126-board.md`.

- `tpa3126` branch: dedicated firmware for the TPA3126 + PCM5122 PCB. The pin map comes from the KiCad netlist of 2026-10-23: PCM5122 SCL moves to GPIO19, the volume pot to GPIO34 (provisional 80–2700 raw endpoints), and the mode button to GPIO22. The low-battery LED and INA236 are removed, and the status LEDs are assumed active-high.
- Added `amp_control`, which sequences PCM5122 XSMT (GPIO18) and TPA3126 SDZ (GPIO27) / MUTE (GPIO23) as the schematic requires. It latches TPA3126 FAULTZ (GPIO35) faults with no automatic retry, and adds `amp` / `amp clear` serial commands. An `esp_restart()` shutdown handler mutes and disables the amplifier on every software restart path.
- Added a DSP output gate so the master level stays at zero until the amplifier is unmuted, then ramps up over 20 ms.
- Added PVDD supply sensing on GPIO36 (÷11 divider) with low/high warnings.
- `/api/status` adds `hardware`, `supply`, `amplifier` and `capabilities.supply_telemetry`. `capabilities.battery_telemetry` now follows the INA236 setting and is `false` on this board.
- Added [docs/tpa3126-board.md](docs/tpa3126-board.md) with the sequencing design and a bench bring-up checklist.

- Mapped the volume-pot wiper to ADC1 GPIO35. The pot now owns the common DSP master level; raw ADC endpoints remain provisional pending bench calibration.

- Added throttled live `[dsp-pot]` serial output while the pot moves, reporting the GPIO35 raw ADC value, filtered value, calibrated position percentage and resulting master gain.

- Added a concise EQ/DSP operator guide with the currently verified configuration, safe adjustment workflow, command examples, persistence behavior and DAC diagnostics.

- Configured the PCM5122 clock tree explicitly for software-controlled three-wire I2S: BCK PLL reference, TI-recommended 44.1/48-kHz ratio-32 PLL values, and fixed DSP/DAC/charge-pump/OSR dividers. Extended `dsp dac` to read back the complete clock configuration.

- Added `dsp dac` PCM5122 register readback so bench diagnostics verify bidirectional ESP32 communication and expose the DAC's clock, analogue-mute, XSMUTE, short-detect, boot and power states.

- Fixed a Snapclient receive-task deadlock when Snapserver disconnects part-way through a message body. Incomplete messages now time out, close the stale socket and reconnect instead of leaving I2S clocking silence indefinitely.

- Fixed false Snapclient output-stall resets during slow or interrupted Spotify stream startup by excluding intentional initial-buffer and rebuffer waits from stall recovery.

- Enabled PCM5122 control on confirmed SDA GPIO21 / SCL GPIO22 at 7-bit address 0x4C (ADR1/ADR2 low). Disabled the unfitted INA236 and made the I2C pin-conflict check conditional on its enable setting. Added an acknowledged DAC initialization log.

- Enabled local echo and send-on-Enter in the project serial monitor, with LF line endings and deasserted DTR/RTS, so DSP commands are visible while typing without holding the ESP32 in reset.

- Fixed the bench DSP boot loop caused by internal-RAM exhaustion during Snapcast task creation: allocate delay/tone storage once in PSRAM, retain small DSP state internally, and force zero output if external allocation fails. Zero-delay programme playback avoids external sample-buffer accesses. Task stacks and DMA sizing are unchanged.

- Added an intentionally unreleased Mission 730 bench DSP: runtime LR4 crossover, semantic HIGH/LOW mapping, six PEQs per driver, trims/mutes/polarity/delay, and a non-persistent source-clocked test tone.
- Preserved Snapcast companion-app LEFT/RIGHT selection before the crossover; Bluetooth always averages L/R. Added fixed-block processing, safe coefficient publication and startup ramps at the shared I2S boundary.
- Extended the existing serial dispatcher with `dsp` commands and explicit schema-versioned Preferences save; added disabled PCM5122 I2C/volume ADC placeholders, optional DAC mute and smoothed common master volume.
- Added host DSP/control tests and `docs/speaker-dsp.md` with command reference, scope checks and hardware-validation limitations. VERSION remains 2.4.0 pending bench verification; no release/tag is prepared.

- Updated repository agent instructions so future release-ready version bumps are committed, tagged, and pushed automatically after verification.

## [2.4.0] - 2026-07-22

- Replaced the GPIO34 resistor-divider/ADC battery input with an INA236 power monitor on I2C (`SDA GPIO21`, `SCL GPIO19`) using a `20 mΩ` shunt.
- Preserved the existing 4S pack voltage-to-percentage curve while adding signed current draw and power usage to the battery monitor.
- Added `battery.current`, `battery.power`, and `capabilities.battery_telemetry` to `/api/status` for companion apps.
- Updated hardware, API, OTA contract, and visible firmware identity documentation for `2.4.0`.

## [2.2.1] - 2026-07-08

- Pinned PlatformIO Git library dependencies to the revisions verified for the `2.2.x` firmware line so GitHub Actions builds no longer pull incompatible upstream `arduino-audio-tools` changes.
- Updated visible firmware version fields and release documentation for `2.2.1`.

## [2.2.0] - 2026-07-08

- Removed the Snapclient DSP/EQ engine, saved DSP preferences, and `/api/dsp` endpoints so the device keeps a lean PCM path focused on stable playback.
- Changed `/api/status` to omit the `dsp` object and advertise `capabilities.snapclient_dsp: false` and `capabilities.snapclient_dsp_update: false`.
- Made `POST /api/channel-mode` apply immediately and persist the selected `stereo` / `left` / `right` mode in the same request so channel routing survives reboot.
- Kept OTA firmware upload behavior unchanged while updating release documentation and visible firmware identity fields for `2.2.0`.

## [2.1.6] - 2026-06-20

- Added `Connection: close` to local control API responses so browser refreshes do not leave extra keep-alive sockets competing with Snapclient playback.
- Preallocated `/api/status` and `/api/dsp` JSON buffers and returned the cached DSP JSON by reference to reduce heap churn during web-app reloads and polling.
- Yielded immediately after local control API responses so the Snapclient and Wi-Fi tasks get scheduler time after browser requests.
- Updated visible firmware version fields and release documentation for `2.1.6`.

## [2.1.5] - 2026-06-19

- Reduced Snapclient control lag by caching the Bluetooth name for `/api/status`, skipping no-op settings persistence, and debouncing channel/power/name NVS writes so chatty companion apps do not flash-write during playback.
- Avoided taking the Snapclient DSP mutex on every PCM write when DSP is disabled, keeping the default Snapserver audio path lighter while controls are being polled.
- Cached generated Snapclient DSP JSON so frequent `/api/status` and `/api/dsp` polling does not rebuild the full EQ profile payload every time.
- Reduced active-DSP audio write locking from two mutex passes to one and kept `POST /api/dsp/reset` on the debounced persistence path.
- Updated visible firmware version fields and release documentation for `2.1.5`.

## [2.1.4] - 2026-06-19

- Debounced persisted DSP preference writes so rapid preset/toggle/slider updates no longer synchronously write ESP32 NVS on every HTTP request while Snapclient audio is playing.
- Reworked live DSP reconfiguration so filter setup happens before taking the audio DSP mutex, then swaps the prepared DSP state under a short lock.
- Flush pending DSP preference saves before restart so the latest settings are not lost during mode switches, OTA reboots, or recovery restarts.
- Updated visible firmware version fields and release documentation for `2.1.4`.

## [2.1.3] - 2026-06-19

- Changed the default Snapclient DSP configuration to a true bypass: DSP disabled, Flat preset, no loudness bass boost, no soft limiter, no gain, and no headroom trim unless a companion app explicitly enables processing.
- Changed the DSP engine so Flat/zero settings with loudness and limiter disabled do not copy or process PCM samples.
- Bumped the stored DSP preference schema so devices with old loudness/limiter defaults fall back to the new bypass defaults after OTA.
- Avoid blocking the Snapclient audio write path when a live DSP update is recalculating filters; if the DSP mutex is busy, the frame is written without DSP processing instead of stalling audio.
- Updated visible firmware version fields and release documentation for `2.1.3`.

## [2.1.2] - 2026-06-19

- Hardened live Snapclient DSP updates so invalid numeric API or stored values cannot poison the EQ coefficients with NaN/Infinity.
- Validated generated biquad coefficients before enabling a filter, falling back to bypass for invalid filter math instead of feeding unstable values into the audio path.
- Reserved the Snapclient PCM DSP work buffer during stream startup to avoid a first-use heap allocation when EQ processing is active.
- Added Snapclient output-stall recovery: if audio output stops while stream data is still buffered or recently arriving, the device logs diagnostics and restarts instead of remaining silent until a manual reboot or mode switch.
- Updated visible firmware version fields and release documentation for `2.1.2`.

## [2.1.1] - 2026-06-18

- Added CORS headers and `OPTIONS` preflight handling to the local control API so browser-based companion apps can reliably send JSON updates without losing contact with the ESP32.
- Updated visible firmware version fields and release documentation for `2.1.1`.

## [2.1.0] - 2026-06-18

- Added writable Snapclient DSP settings: `GET /api/dsp`, partial `POST /api/dsp`, and `POST /api/dsp/reset`.
- Reworked Snapclient DSP control around commercial-style EQ presets, with 14 firmware profiles, a 5-band biquad preset engine, layered bass boost, loudness on/off, and balance as the companion-app friendly controls.
- Persisted DSP settings in ESP32 preferences/NVS, with invalid stored values falling back to `SNAPCLIENT_DSP_CONFIG`.
- Applied DSP changes live to the Snapclient PCM stage while audio is running, with clamped ranges for bass boost, channel gain, balance, loudness boost, headroom, and limiter ceiling.
- Added `capabilities.snapclient_dsp_update` to `/api/status`.
- Updated visible firmware version fields and release documentation for `2.1.0`.

## [2.0.0] - 2026-06-18

- Added a Snapclient-only EQ/DSP stage after Opus decode and channel routing: 3-band biquad EQ (low shelf, mid peaking, high shelf), per-channel gain/balance, volume-aware loudness bass boost, optional output headroom, and a final soft limiter. Bluetooth mode remains unchanged.
- Added compiled DSP settings to `/api/status` under `dsp` and advertised `capabilities.snapclient_dsp` so companion apps can display the active firmware tuning.
- Documented `SNAPCLIENT_DSP_CONFIG` as the firmware tuning point for the first DSP implementation.
- Updated visible firmware version fields and release documentation for `2.0.0`.

## [1.3.1] - 2026-06-13

- Quiesce the Snapclient audio pipeline when an OTA firmware upload starts: the music fades out quickly, then the decode and network tasks are stopped and I2S is flushed, so the flash write and HTTP upload get an idle device instead of competing with Opus decode and the Snapcast stream for CPU and Wi-Fi. This makes OTA updates far more reliable while music is playing. If an OTA fails after audio was stopped, the device reboots to recover playback (the update does not commit, so it stays on the current firmware).
- Removed the unused optional I2S MCLK support and its `board_config.h` settings. The firmware never drives an MCLK pin; PCM5102-style DACs derive their clocks from BCLK.
- Cleaned up the repository documentation for sharing: rewrote the README to be friendlier and better structured, removed MCLK references throughout, and aligned the visible firmware version fields across the docs.
- Updated visible firmware version fields and release documentation for `1.3.1`.

## [1.3.0] - 2026-06-13

- Fixed Snapclient channel routing: `stereo` / `left` / `right` now actually re-routes the decoded audio. The setting was previously saved and reported over the API but never applied, because the Snapclient output wrote straight to the I2S stream and bypassed the routing path. Routing now runs in the final PCM output probe, so `POST /api/channel-mode` takes effect immediately with no reboot.
- Moved the Snapclient network receive task to core 0 so the Opus decode/output task (pinned to core 1 by the Snapclient library) gets a dedicated core. This targets the periodic short play/pause stutter caused by packet receive preempting Opus decode on the shared core.
- Hardened the compressed Snapclient queue against byte-buffer overflow: an oversized chunk is now dropped whole instead of being partially written, keeping the size queue and byte buffer in lockstep rather than desyncing Opus frame boundaries.
- Retuned the Snapclient rebuffer thresholds from `10% -> 40%` to `5% -> 15%` so a low-buffer refill is a short blip instead of a multi-second silence the higher resume target could force.
- Added a Wi-Fi loss grace period: Snapclient mode now waits up to five 1 s monitor checks (and nudges an explicit reconnect) before falling back to a restart, so a brief link blip no longer reboots the device mid-playback.
- Reserved the consume-side chunk buffer up front to avoid a mid-stream allocation in the audio copy task.
- Removed unused PCM-era code (`SnapcastPcmDecoder`, `PcmProbePrint`) left over from before the Opus transport switch.
- Left the Bluetooth A2DP -> I2S output path unchanged.
- Updated visible firmware version fields and release documentation for `1.3.0`.

## [1.2.1] - 2026-06-13

- Raised the Snapclient network receive task priority above the Opus decode/output task so compressed packets keep filling while audio is decoded.
- Lowered the Opus decode/output RTOS task priority from `5` to `4`.
- Removed the extra fixed 1 ms delay after each Snapclient loop pass and reduced the processor fast-loop yield from 5 ms to 1 ms.
- Updated visible firmware version fields and release documentation for `1.2.1`.

## [1.2.0] - 2026-06-13

- Switched Snapclient mode from the project-local PCM decoder to the upstream `OpusAudioDecoder` for compressed Snapcast transport testing.
- Changed the Snapclient output fallback format to 48 kHz, 16-bit, stereo to match Opus decode output.
- Retuned the Snapclient compressed transport queue to start at `20%` and rebuffer at `10% -> 40%` while keeping a `131072` byte queue.
- Updated Snapserver documentation for `codec=opus` with a `44100:16:2` librespot FIFO input profile.
- Updated visible firmware version fields and release documentation for `1.2.0`.

## [1.1.4] - 2026-06-12

- Increased the Snapclient PCM output queue from `65536` bytes to `131072` bytes to provide more Wi-Fi jitter cushion for 44.1 kHz PCM playback.
- Re-enabled Snapclient rebuffering so low queue fill triggers a short refill pause instead of playing through underruns as distortion.
- Raised the Snapclient initial activation threshold to `85%` and changed rebuffer thresholds to `35% -> 80%`.
- Updated visible firmware version fields and release documentation for `1.1.4`.

## [1.1.3] - 2026-06-10

- Changed the Snapclient PCM stream profile from `48000:16:2` to `44100:16:2` so the firmware default matches 44.1 kHz librespot and Snapserver sources.
- Updated the Snapserver setup documentation, API examples, OTA contract examples, and visible firmware version fields for `1.1.3`.

## [1.1.2] - 2026-05-27

- Increased Snapclient effective output level by changing `SNAPCLIENT_OUTPUT_GAIN` from `0.70` to `0.85` and `SNAPCLIENT_FINAL_PCM_GAIN` from `0.50` to `1.00`.
- Patched Snapclient server-settings handling so volume-only changes no longer trigger a silence burst through the mute path.
- Raised the Snapclient RTOS output-drain task priority above the Snapclient network loop so queued PCM gets handed to I2S with less scheduling jitter.
- Removed the extra 1 ms output-task delay after successful queued PCM writes, allowing the task to drain available audio chunks continuously.
- Stopped hot-path PCM peak/stat accumulation when periodic audio stats are disabled.
- Clarified local build and release documentation so VS Code links and OTA firmware paths are portable across Windows, macOS, and Linux.
- Ignored macOS `.DS_Store` metadata files so local VS Code work does not add release-noise files.

## [1.1.1] - 2026-05-09

- Added a low-battery warning LED on GPIO14 for the red RGB LED channel.
- Changed status LED behavior so battery-powered devices at or below 20% alternate once per second between the active mode LED and the red low-battery LED.
- Kept the low-battery LED disabled when the saved power source is `mains` or battery sensing is unavailable.

## [1.1.0] - 2026-05-08

- Added a persisted `battery` / `mains` power-source setting for Snapclient mode.
- Added `power_source` and `capabilities.power_source` to `/api/status`.
- Added `POST /api/power-source` so companion apps can change the saved power source after deployment.
- Suppressed battery voltage/percentage reporting when the saved power source is `mains`.

## [1.0.3] - 2026-05-08

- Changed Snapclient/Wi-Fi LED behavior so it blinks while connecting to Wi-Fi and stays solid once connected.

## [1.0.2] - 2026-05-07

- Removed Snapclient playback-idle restarts so the device no longer reboots when powered on with no audio playing.
- Changed the reported project name from `ESP32 Audio Client v9.30` to `ESP32 Audio Client`; firmware build numbers remain in `version` and `firmwareVersion`.
- Changed release notes so the "Changes Since" section only lists changes from the immediately previous firmware version.

## [1.0.1] - 2026-05-07

- Fixed Snapclient startup behavior so an initial Wi-Fi connection failure no longer causes a reboot loop.
- Added Wi-Fi startup retry handling after connection failure.
- Added serial Wi-Fi failure diagnostics showing the configured SSID, connection status, scan count, whether the target SSID is visible, and best RSSI when found.
- Changed release firmware builds to require Wi-Fi credentials from GitHub Actions secrets instead of silently compiling the placeholder example credentials.
- Removed the changelog file from GitHub release artifacts; release summaries now live in `RELEASE-NOTES.md`.

## [1.0.0] - 2026-05-07

- Promoted the firmware release line to `v1.0.0`.
- Added a repo-root `VERSION` file as the canonical firmware version source.
- Injected the firmware version into PlatformIO builds so serial boot logs, `/api/status`, and the Snapserver hello version stay aligned.
- Added a release workflow check that requires `v*` tags to match `VERSION`.
- Added agent release guidance for semantic version bumps and release documentation updates.

## [0.14.0] - 2026-05-07

- Added Snapclient-mode OTA firmware update support through `POST /api/firmware`.
- Added OTA capability, update state, board, flash size, and OTA partition size fields to `/api/status`.
- Clarified the OTA firmware update contract for SnapControl app implementation and firmware endpoint behavior.
- Removed historical change-summary sections from the README so version notes live only in this changelog.

## [0.13.4] - 2026-05-07

- Added Snapclient restart diagnostics for heap, Wi-Fi, task state, and PCM queue counters before automatic recovery restarts.
- Checked Snapclient loop task creation and fail cleanly with diagnostics if the task cannot be started.
- Stopped the Snapclient loop and processor before restart muting so mode/recovery restarts quiesce audio writes first.

## [0.13.3] - 2026-05-06

- Added automatic Snapclient-mode restart after a sustained decoded-output idle timeout so stalled Spotify/Snapserver playback can recover without manual mode switching.

## [0.13.2] - 2026-05-06

- Changed the Wi-Fi and Bluetooth status LED defaults to active-low for common-anode RGB LED wiring.

## [0.13.1] - 2026-05-06

- Changed Bluetooth LED behavior so it blinks while waiting for a source and stays solid when a Bluetooth client is connected.

## [0.13.0] - 2026-05-06

- Added a Snapclient-mode control API endpoint for saving the Bluetooth device name used on later Bluetooth boots.

## [0.12.3] - 2026-05-06

- Added short software audio fade-in on I2S startup and fade-to-mute before mode-switch restarts to reduce clicks and pops.

## [0.12.2] - 2026-05-06

- Reduced the Bluetooth-mode I2S DMA buffer footprint so I2S can start after the Bluetooth stack has allocated its internal task.

## [0.12.1] - 2026-05-06

- Started the Bluetooth A2DP stack before opening I2S so Bluetooth mode can allocate its internal task before the audio DMA buffers.

## [0.12.0] - 2026-05-06

- Updated the board pinout for SENSE on GPIO34, the mode button on GPIO23, and dedicated active-high Wi-Fi and Bluetooth LEDs on GPIO32/GPIO33.

## [0.11.0] - 2026-05-06

- Added configurable 4S battery monitoring for Snapclient mode using an ADC1 battery divider input.
- Added pack battery voltage and estimated percentage to the Snapclient control API status response.
- Added `API.md` as a compact companion-app API reference.

## [0.10.1] - 2026-05-06

- Added `firmwareVersion` to the Snapclient control API status response and aligned the Snapserver-reported Snapclient version with the firmware version.

## [0.10.0]

- Added a Snapclient-mode HTTP control API for companion apps to read firmware capabilities and set local channel routing.
- Added persistent Snapclient channel routing modes: stereo, left-to-both-DAC-channels, and right-to-both-DAC-channels.
- Documented the SnapApp control API and clarified that Bluetooth mode ignores local channel routing.

## [0.9.29]

- Moved private Wi-Fi credentials out of the committed configuration and into a local `include/secrets.h` file.
- Added `include/secrets.example.h` as the copyable template for local builds.

## [0.9.28]

- Replaced the fixed `1.0x` Snapclient timing path with a tightly clamped dynamic sync so small long-run clock drift can be corrected without audible pause-and-refill behavior.
- Re-enabled the Snapclient resampler for gentle drift correction while limiting it to a very narrow range around unity.
- Disabled the hard Snapclient rebuffer intervention by default, since the repeated stop-and-refill cycle itself was becoming audible.

## [0.9.27]

- Kept the deeper queue and rebuffer behavior from `0.9.26`.
- Stopped printing repeated `rebuffer-start` and `rebuffer-end` lines while periodic stats are disabled.
- Left warning and fault logging intact so real failures still show up in the serial monitor.

## [0.9.26]

- Increased the Snapclient queue depth and raised the startup/resume cushion so the WROVER keeps a healthier PCM reserve during Wi-Fi jitter.
- Made the low-buffer rebuffer thresholds explicit and more conservative so playback recovers before the live queue is nearly empty.
- Reduced repeated `sync-wait` startup chatter so the serial monitor stays quieter during bring-up.

## [0.9.25]

- Added Snapclient queue re-buffering when the live PCM cushion falls below a low-water mark.
- Added explicit `rebuffer-start` and `rebuffer-end` log lines for the low-buffer recovery path.

## [0.9.24]

- Added a one-shot Snapclient PCM first-write probe so early decoded output can be verified without re-enabling continuous log spam.
- Kept the log volume low so live playback testing still avoids the old serial flood.

## [0.9.23]

- Fixed a Snapclient boot crash caused by re-opening the shared I2S stream during PCM codec-header setup.
- Kept the shared Bluetooth/I2S output ownership unchanged and limited the fix to the Snapclient wrapper path.

## [0.9.22]

- Disabled periodic Snapclient PCM and queue-stat heartbeat logs by default during live playback testing.
- Kept startup, format-change, and warning/error logs active so failure states still show up clearly.

## [0.9.21]

- Reduced the ESP32 core log level so verbose per-packet Snapclient library info logs no longer run during normal playback.
- Moved the Snapclient processing loop back onto its own RTOS task to match the earlier stable bench profile more closely.
- Added a startup log for the dedicated Snapclient task configuration.

## [0.9.20]

- Switched the Snapclient PCM path to fixed Snapcast timing so the ESP32 no longer chases dynamic playback-factor updates during normal PCM playback.
- Disabled the Snapclient-only resampler/boost stage in the project-local Snap output path to prioritize clean PCM output over elastic clock correction.
- Added startup logs for the fixed-sync factor and intentionally disabled Snapclient resampler.

## [0.9.19]

- Added a final Snapclient-only PCM gain stage immediately before I2S so the actual outgoing samples have guaranteed headroom.
- Added a startup log for the final Snapclient PCM gain.
- Left Bluetooth mode, mode switching, and the shared I2S output path unchanged.

## [0.9.18 and earlier]

- Added a Snapclient-only gain trim before the shared resampler/output path to reduce distortion from full-scale PCM material.
- Fixed the Snapclient PCM header handoff so the parsed WAV header format is pushed into the active downstream stream even when the library exposes the target as `Print`.
- Added clearer Snapclient PCM header and I2S format-update logging.
- Reverted Snapclient mode from Opus back to the project-local PCM decoder after isolating distortion and stop behavior to the Opus path.
- Added focused Snapclient queue, PCM-format, playback-idle, and PCM activity logging so the serial monitor shows where playback stalls.
- Retargeted the firmware to the ESP32-WROVER-IE-N16R8 with a project-local PlatformIO board definition and 16 MB flash partitioning.
- Added centralized board pin mapping, including external DAC MCLK output and a boot-time mode select button.
- Split the firmware into boot-selected Snapclient and Bluetooth receiver modes while keeping the external I2S DAC path shared.
- Enabled PSRAM-aware buffering for more stable playback on the WROVER hardware.
- Updated the README and Snapserver notes for the `0.4.0` prototype revision.
- Changed the boot selector to a momentary startup button with Snapclient as the default mode.
- Added a dedicated mode-status LED pin with steady Snapclient indication and blinking Bluetooth indication.
- Changed the mode button so cold boot always starts in Snapclient and runtime button presses reboot into the opposite mode.
- Made I2S MCLK optional through a central board configuration flag, with MCLK disabled by default for PCM5102-style builds.
- Fixed Snapclient PCM playback by replacing the generic WAV decoder with a local decoder that handles the truncated Snapcast PCM wrapper correctly.
- Added serial commands to switch between Snapclient and Bluetooth modes without the physical mode button during bring-up.
- Fixed the reboot handoff for requested mode changes so the next mode survives reset reliably.
- Changed Snapclient mode to use a fixed playback sync factor for more stable PCM bring-up on the ESP32 target.
- Switched Snapclient mode over to the upstream Opus decoder path and updated the Snapserver documentation to use `codec=opus`.
- Switched the Opus Snapclient path back to dynamic clock synchronization and restored a positive `172 ms` processing lag for better playback timing.
- Reverted the experimental dynamic Opus timing change after it caused silence, returning Snapclient mode to the earlier fixed-sync Opus behavior.
- Increased the Snapclient Opus queue and I2S DMA buffering to improve playback stability on the WROVER hardware.
- Fixed the boot loop from the oversize I2S DMA buffer setting and clamped the DMA size to the ESP32 driver's valid range.
- Lowered the Snapclient queue activation threshold so the larger Opus queue starts playback earlier instead of waiting for a near-full buffer.
- Enabled info-level runtime logging to expose the Snapclient queue and synchronization behavior during silent Opus playback debugging.
- Increased the Snapclient RTOS queue entry slot count after logs showed `size_queue full` while plenty of byte-buffer space was still available.
- Added a project-local Snapclient output wrapper so Opus decoder startup failures are logged clearly instead of silently returning zero-byte writes.
- Added a safe fallback to the configured 48 kHz, 16-bit, stereo format when Snapclient Opus audio info arrives invalid.
- Reduced the Snapclient Opus queue size and activation threshold after logs showed the RTOS output task was waiting too long to start playback.
