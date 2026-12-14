# Mission 730 active speaker DSP — unreleased bench implementation

This working tree adds an electrical two-way crossover. It does not prescribe an
acoustic alignment for the unmeasured Mission drivers. `VERSION` remains `2.4.0`;
this is intentionally not tagged or published as a release before bench validation.

## Existing pipeline and integration

The existing Snapcast path is Opus decode → SnapOutput server volume and fixed
0.85 headroom factor → existing clock-drift resampler → AudioProbeStream.
`AudioProbeStream` still calls the existing `routeStereo16` helper with the live
companion-app channel setting. LEFT duplicates source L; RIGHT duplicates source R.
The DSP averages that selected pair to mono, so the chosen source channel feeds
both crossover branches. The existing `stereo` setting averages L/R at this new mono
boundary. The companion API, available channel-mode names, persistence, and HTTP
responses are unchanged; PCM5122 output mapping is only a shell DSP setting.

Bluetooth's existing stream-reader callback still calls AudioOutputController.
Its samples always become `0.5*L + 0.5*R`, independent of Snapcast channel mode.
The callback registration and Bluetooth transport are unchanged. The default-rate
assignment was moved immediately before A2DP start, so a negotiated-rate callback
during start cannot be overwritten by the fallback afterward.

AudioOutputController now runs the shared Engine before its existing I2S writer.
Snapcast's fixed final trim and OTA fade gate the processed output, including the
test tone. Existing restart gain handling remains in place. No source PCM can
bypass the crossover on either configured path. Invalid formats and malformed
partial frames are discarded/zeroed, not passed through as broadband HIGH audio.
The existing I2S DMA auto-clear handles underruns; no partial-frame assembler or
sample-rate conversion was added.

The input/output format remains interleaved signed 16-bit stereo. Snapcast uses
48 kHz; Bluetooth defaults to 44.1 kHz and follows negotiated-rate notifications.
DSP supports 32–96 kHz. Coefficients use the actual notified rate. A runtime rate
change that invalidates a configured frequency holds output at zero until the
settings are corrected; `dsp defaults` is the complete recovery option.

Existing scheduling is preserved: Snapcast receive task core 0, priority 5;
Opus/output task core 1, priority 4 with a 10 KiB stack. The compressed queue remains
131072 bytes. I2S settings remain Snapcast 24 × 1024, Bluetooth 8 × 512 in the
existing library's DMA configuration units. The library translates those settings
to DMA lengths. The DSP works in at most 128-frame/512-byte sub-blocks within the
existing writers. AudioProbeStream's growable routing buffer was replaced with a
fixed 512-byte buffer, eliminating allocation there.

## Files changed and scope boundary

| Files | Purpose |
| --- | --- |
| `include/audio_dsp.h`, `src/audio_dsp.cpp` | Portable DSP configuration, math, mailbox, filters, delay and oscillator |
| `include/dsp_control.h`, `src/dsp_control.cpp` | Existing Preferences integration, command handlers, main-loop coefficient preparation, ADC and optional PCM5122 control |
| `include/audio_output_controller.h`, `src/audio_output_controller.cpp` | Shared DSP-before-I2S boundary, source-rate notification and restart mute hook; atomic live channel-mode access |
| `include/audio_probe_stream.h` | Keep existing Snapcast source selection upstream; fixed routing blocks, DSP output handoff and final trim/OTA tone gate |
| `include/board_config.h` | Confirmed PCM5122 pins/address, disabled INA236 and remaining ADC placeholder |
| `include/mode_switch_controller.h`, `src/mode_switch_controller.cpp` | Line-based serial dispatcher: `dsp ...` and `amp ...` lines, and the mode commands `b`, `s`, `t`, `?` acted on only as whole lines (a mistyped line is reported, never read as mode keys) |
| `src/main.cpp` | Initialize DSP before source startup and service controls from the existing main loop |
| `src/bluetooth_mode.cpp` | Move fallback-rate assignment before A2DP start so an early negotiated-rate callback survives |
| `scripts/test_dsp.py`, `tests/dsp/core_test.cpp`, `tests/dsp/control_test.cpp` | Host DSP, routing and shell/persistence checks |
| `tests/dsp/stubs/Arduino.h`, `tests/dsp/stubs/Preferences.h`, `tests/dsp/stubs/Wire.h` | Host-only hardware/persistence substitutes |
| `README.md`, `CHANGELOG.md`, `RELEASE-NOTES.md`, `docs/speaker-dsp.md` | Unreleased status, build evidence, configuration and bench instructions |

Outside the audio engine, only the serial dispatcher, startup/service hooks,
hardware configuration, and the narrow Bluetooth rate-order fix changed. No
Snapcast network, Wi-Fi, Bluetooth transport, companion API, OTA implementation,
task affinity, DMA sizing, dependency revision or partition configuration changed.

## Pin configuration

Confirmed DAC and volume-pot wiring in `include/board_config.h`:

```cpp
PCM5122_I2C_SDA_PIN = 21;
PCM5122_I2C_SCL_PIN = 22;
VOLUME_ADC_PIN = 35;       // IO35
```

GPIO35 is an ADC1 input-only pin and is connected to the pot wiper.
ADC2 is unsuitable during Wi-Fi use. The unused INA236 is disabled, allowing the
DAC to use GPIO21 on `Wire1`; do not re-enable it on overlapping pins. Both DAC
ADR straps are low, so
`PCM5122_I2C_ADDRESS` is the confirmed 7-bit address `0x4C`. Both
SDA/SCL must be configured together. Detected setup/unmute failures hold DSP at zero.

Pot ADC configuration is 12-bit, 11 dB attenuation, 20 ms polling, exponential
smoothing alpha 0.15, and 0.5 dB update hysteresis. Measure the usable raw endpoints
and edit `VOLUME_ADC_MIN/MAX` (provisional 0/4095); these are not calibrated voltage
endpoints. `VOLUME_MIN_DB` is −45 dB on the TPA3126 board. The bottom 2% mutes, the remaining
travel maps linearly in dB (logarithmic amplitude), and the top 0.5% reaches 0 dB.
The pot controls one common master target; it never changes driver trims. Ensure
the wiper voltage stays within the ESP32 input limits and check both endpoints
before connecting populated power amplifiers. During movement, throttled
`[dsp-pot]` serial lines show the raw reading, filtered reading, normalized
position and applied master gain for bench verification.

## Defaults and gain handling

The engine is shared with ESP32BTAudioClient (`audio_dsp`). Each branch has its
own high-pass and low-pass (`off`, `lr2`, `bw2`, `lr4` or `bw4`, independent
frequencies), eight PEQ slots, trim, polarity, mute and delay. Two complete
tunings (presets) are stored; `dsp preset rew|original` switches between them
with the 10 ms fade described below.

| | `rew` (default at boot) | `original` |
| --- | --- | --- |
| HIGH (tweeter) | HPF 3500 Hz LR4, 0 dB, 0.04167 ms delay (2 samples at 44.1/48 kHz), normal | HPF 2400 Hz LR4, 0 dB, no delay, normal |
| LOW (woofer) | LPF 3500 Hz LR4, HPF 75 Hz BW4 (subsonic), 0 dB, no delay, normal | LPF 2400 Hz LR4, 0 dB, no delay, normal |
| PEQ | 8 per branch, all bypassed | 8 per branch, all bypassed |

The `rew` preset came from REW measurements of a Sony two-way speaker on the
BluetoothClassD board, which drives the tweeter with no series capacitor. The
tweeter delay is there because that woofer's sound arrived later. On this board
JP1 open puts C21 (47 µF) in series with the tweeter: with a 4 Ω tweeter that is
a first-order high-pass near 850 Hz, adding about 14° of phase lead (≈11 µs) and
0.25 dB loss at 3.5 kHz. Re-measure with REW on this board and adjust the delay,
trims and crossover before relying on the preset.

- HIGH → PCM5122 LEFT; LOW → PCM5122 RIGHT.
- PEQ stored definition: peak, 1000 Hz, Q=0.70710678, 0 dB, bypassed.
- Master 0 dB with ADC disabled; an enabled pot starts muted pending its reading.
- Tone off on every boot; default command level −30 dBFS.

The local master gain is in the DSP before the split. A configured pot owns this
same target; the shell master setter is then refused. Without a pot, the shell
controls it. PCM5122 digital volume is fixed at unity, so there is no second local
listening-volume stage. Existing upstream Snapcast/phone source volume remains
unchanged and can still attenuate programme audio; the internally generated tone
replaces that programme input and therefore bypasses upstream source volume.

DSP filtering uses floating point, preserving headroom between sections. Final
PCM conversion saturates to −32768…32767 and counts clipped samples in status.
Automatic headroom: after every change the firmware computes each branch's peak
steady-state gain (filters, PEQ and trim) over 10 Hz–0.49 × Fs and at every PEQ
centre. If either peak exceeds 0 dB, the shared input is turned down by that
amount, equally for both branches so their balance is unchanged. `dsp status`
and each command reply show it. This is a steady-state bound: filter transients
and virtual-bass harmonics can exceed it. The limiter (on at 0 dBFS by default,
see below) catches them; anything left saturates and is counted as clips. Saturation prevents integer wraparound but
clipped HIGH output can still be harmful. The provisional crossover alone does
not establish safe drive levels for an unmeasured tweeter.

PEQ uses the [RBJ biquad equations documented by W3C](https://www.w3.org/TR/audio-eq-cookbook/).
Shelves take **Q**, not REW shelf slope S; translate exported settings accordingly.

## Enhancement stages

Three optional stages, each switchable and tuneable per preset. Edits apply to
the active preset with the usual 10 ms fade; `dsp save` keeps them. Loudness and
virtual bass are **off** by default. The limiter is **on at 0 dBFS**, so it only
acts where the output would otherwise hard-clip.

Turn loudness and virtual bass off (or use a preset without them) while taking
REW measurements, or the measured response will depend on the pot position and
programme. The limiter at 0 dBFS never touches a −12 dBFS sweep.

Order: mono sum → master × auto headroom → **virtual bass** → **loudness** →
per-driver filters, PEQ, trim, delay → **limiter** → DAC.

### Loudness compensation (`dsp loud`)

Hearing loses bass (and a little treble) at low listening levels. The boost
follows the DSP master level (the volume pot, or `dsp master` without one). It
is zero at or above the reference level and grows by `slope` dB for each dB
below it, up to the bass maximum. The treble shelf scales in proportion and
reaches its own maximum at full boost. Snapcast server and phone source volume is applied
before the DSP and is not included, so leave it high and use the pot.

The shelves are first-order and added in parallel (`x + k·lowpass(x)`), so they
only ever boost and the boost glides with the pot without resetting filters.
With reference ≤ 0 dB and slope ≤ 1, master + boost never exceeds 0 dB, so no
extra headroom is needed.

| Command | Range | Default |
| --- | --- | --- |
| `dsp loud on` / `off` | | off |
| `dsp loud ref <dB>` | −60…0 dB master level with no boost | −20 |
| `dsp loud slope <dB/dB>` | 0…1 | 0.25 |
| `dsp loud bass <dB> [Hz]` | 0…12 dB maximum, corner 40…400 Hz | 6 dB, 100 Hz |
| `dsp loud treble <dB> [Hz]` | 0…12 dB maximum, corner 2000…16000 Hz | 0 dB, 8000 Hz |

`dsp status` shows the bass boost currently applied (`now=+x dB`). Tuning: set
the pot to the level where the speaker sounds balanced (where you measured it)
and use that master level as `ref`; then lower the pot and raise `slope` until
quiet listening keeps its bass without sounding boomy.

### Virtual bass (`dsp vbass`)

Adds harmonics of bass below the woofer's useful limit so the ear infers the
missing fundamental. Content below the cutoff is normalised by its RMS envelope
and passed through Chebyshev polynomials, which give exact 2nd and 3rd
harmonics of a tone in proportion to its level. The harmonic band (cutoff to
4 × cutoff) is mixed back in. Real sub-bass is not removed; the woofer's
subsonic high-pass still protects it.

| Command | Range | Default |
| --- | --- | --- |
| `dsp vbass on` / `off` | | off |
| `dsp vbass freq <Hz>` | 40…250 Hz cutoff | 80 |
| `dsp vbass level <dB>` | −30…+6 dB harmonic level | −6 |
| `dsp vbass blend <0..1>` | 0 = 2nd harmonic (warmer), 1 = 3rd (tighter) | 0.5 |

Start with the cutoff near the woofer's measured −3 dB point (or the port
tuning) and the level around −10 dB, then raise it until bass lines stay
audible on small-speaker-unfriendly tracks. Too much sounds thick or buzzy.
The harmonics are not included in automatic headroom; the limiter catches
peaks.

### Limiter (`dsp limit`)

Look-ahead peak limiter on both driver outputs with one shared gain, so the
tweeter/woofer balance holds while it works. The look-ahead is 32 samples
(0.73 ms at 44.1 kHz, 0.67 ms at 48 kHz) and adds that latency to both outputs
while the limiter is on. Gain reaches the required reduction within the
look-ahead and recovers at the release time. Hard clipping (`clips=`) only
remains as a last resort.

| Command | Range | Default |
| --- | --- | --- |
| `dsp limit on` / `off` | | on |
| `dsp limit threshold <dBFS>` | −24…0 | 0 |
| `dsp limit release <ms>` | 10…2000 | 150 |

`dsp status` reports the largest gain reduction since the previous status
(`maxReduction`). A lower threshold protects the drivers at the cost of
dynamics; set it from the level where the drivers start to distort or bottom
out on the bench.

### Processing load

`dsp load` (and `dsp status`) reports the average DSP time since the previous
report as a share of real time on one core, plus the per-128-frame time and
budget. `max128FrameBlock` is the worst case including pre-emption by the radio
stack, so it overstates the DSP's own cost.

`dsp bench` needs no audio. It runs a temporary engine on noise and reports the
cost of the active preset with each stage on its own and all together. It needs
about 2.3 KB of free internal RAM for that engine. Measured on the TPA3126
WROVER board at 48 kHz with the `rew` preset (2026-11-28):

| Configuration | µs per frame | Share of one core |
| --- | --- | --- |
| Filters only | 2.79 | 13.4 % |
| + limiter | 3.49 | 16.7 % |
| + loudness | 3.00 | 14.4 % |
| + virtual bass | 4.36 | 20.9 % |
| All stages | 5.26 | 25.2 % |

The Bluetooth source runs the DSP inside the A2DP data callback on core 0,
alongside the SBC decoder and the Bluetooth stack, so keep the per-sample loop
free of library calls. The first version of the limiter scanned all 32
look-ahead peaks with `fmaxf` for every sample. On the ESP32 that is a libm call
(with two `__fpclassifyf` calls), and with A2DP playing it starved the core 0
idle task until the task watchdog rebooted the board. The limiter now keeps a
monotonic sliding-maximum queue (about two comparisons per sample) and divides
only when the window peak changes. The biquad step is forced inline.

## Complete serial command reference

Use the existing 115200-baud serial connection. Project monitor settings enable
local echo and send-on-Enter; restart the monitor after updating the project.
Only one monitor may hold the serial port at a time. Commands are lowercase and finish
with CR or LF. Existing `b`, `s`, `t`, `?` and help shortcuts continue to work
outside DSP lines. Maximum DSP line length is 191 characters; overflow is discarded.

In Snapclient (Wi-Fi) mode the same commands also run from a web page at
`http://<client-ip>:8080/dsp`, or `POST /api/dsp` with one command per line
(see [control-api.md](control-api.md)). Replies are echoed on serial.
`<output>` means `high` or `low`; `<slot>` is an integer 1–8. Edits apply to the active preset.

| Command | Effect / range |
| --- | --- |
| `dsp help` | Show command summary |
| `dsp status` | Desired settings, pending state, source/route, requested/applied Fs, coefficient validity, mapping, master target/ADC, every PEQ, mutes, polarity, delays/samples, DAC state, tone, clip counter and block timing |
| `dsp dac` | Read back PCM5122 PLL/divider and mute/format/volume settings plus detected clock, analogue mute, XSMUTE, short, boot and power-state monitors over I2C |
| `dsp preset` | List presets and show the active one |
| `dsp preset rew` / `original` | Switch the active preset (faded) |
| `dsp <output> hpf <Hz> [lr2\|bw2\|lr4\|bw4]` | High-pass for that branch, 20…0.45 × Fs; keeps the type if omitted (LR4 if it was off) |
| `dsp <output> lpf <Hz> [lr2\|bw2\|lr4\|bw4]` | Low-pass for that branch; a branch's high-pass must be below its low-pass |
| `dsp <output> hpf off` / `lpf off` | Remove that filter |
| `dsp crossover <Hz>` | Shortcut: HIGH high-pass and LOW low-pass to the same frequency (LR4 if they were off) |
| `dsp map high-left` | HIGH=LEFT, LOW=RIGHT |
| `dsp map high-right` | HIGH=RIGHT, LOW=LEFT |
| `dsp master <dB>` | −80…0; −80=mute; available only with ADC disabled |
| `dsp <output> gain <dB>` | −24…+6 |
| `dsp <output> mute on` / `off` | Mute/unmute that semantic output |
| `dsp <output> polarity normal` / `invert` | Set polarity |
| `dsp <output> delay <ms>` / `delayus <µs>` | 0…10 ms, rounded to the nearest sample; status shows samples and µs applied |
| `dsp <output> peq <slot> peak <Hz> <Q> <dB>` | Define and enable peaking EQ |
| `dsp <output> peq <slot> lowshelf <Hz> <Q> <dB>` | Define and enable low shelf |
| `dsp <output> peq <slot> highshelf <Hz> <Q> <dB>` | Define and enable high shelf |
| `dsp <output> peq <slot> notch <Hz> <Q>` | Define and enable notch |
| `dsp <output> peq <slot> on` / `off` | Enable / bypass existing definition |
| `dsp <output> peq <slot> clear` | Reset one slot to bypassed flat default |
| `dsp <output> peq clear` | Reset all eight slots for that output |
| `dsp tone <Hz> [dBFS]` | Replace mono programme input; omitted level is −30 dBFS |
| `dsp tone off` | Fade back to normal programme input |
| `dsp loud …` / `dsp vbass …` / `dsp limit …` | Enhancement stages; see above |
| `dsp load` | Average DSP load since the last report |
| `dsp bench` | Offline DSP cost per stage, no audio needed |
| `dsp defaults` | Reset the active preset to its defaults in RAM and turn tone off |
| `dsp defaults all` | Reset both presets and select `rew` |
| `dsp save` | Save both presets and the active preset, excluding tone |

PEQ frequency: 20…0.45 × Fs; Q: 0.1…20; gain: −24…+12 dB. Bypassed definitions
are also validated. Tone frequency: 20…0.45 × Fs; level: −80…−12 dBFS. Numbers must
be finite, and extra arguments or invalid values produce errors without changing
settings. High shelf Q can produce resonant overshoot; begin with 0.707.

Changes apply without reboot on incoming audio blocks. Topology, mapping, trim,
mute, delay, polarity and tone edits fade both outputs down over 10 ms, exchange
prepared settings at zero, clear all filter/delay state, and fade back over 10 ms.
This intentional short level dip avoids interpolating unstable coefficients or
crossfading LOW audio into the HIGH connector during a map change. Updates can
wait for the current exchange, with later RAM edits coalescing into the next one.
Master/pot changes use a per-sample gain slew taking at most 20 ms for a full-scale
change, without resetting filters. Existing queued I2S audio adds control latency.

## Persistence and startup

The existing Arduino `Preferences` mechanism stores one 724-byte blob in namespace
`speaker-dsp`, key `config`, schema 3: both presets (each with its loudness,
virtual-bass and limiter settings), the active preset and the shell master. Size,
schema, finite ranges, enums and generated coefficients are checked on boot.
Missing/incompatible/invalid data selects complete defaults. Older saves are
migrated by the shared `audio_dsp::loadStore`: a 612-byte schema-2 blob keeps both
presets' filters, PEQ, trims and delays and gets the enhancement defaults; a
232-byte schema-1 blob becomes the `original` preset (crossover, trims, delays,
polarity, mutes, mapping and PEQ 1–6) and `rew` gets its defaults. Run `dsp save`
to write the migrated store. Settings are shared by both sources; source-channel selection continues
to use its existing separate store. Tone frequency/level are outside the persisted
structure. Neither shell edits nor pot movement writes flash. `dsp defaults` does
not erase the saved configuration; only `dsp save` commits RAM settings. Pot
position is read live at boot and does not overwrite the saved shell-master value.

Save executes in the main loop, never the audio writer. ESP32 flash operations may
still stall execution even when requested from another task; pause streaming for
critical measurement saves if required. Hardware NVS endurance, power-loss recovery
and save-under-playback behaviour need bench verification.

DSP is held at zero initially. Setup loads/validates settings and prepares
coefficients before starting sources. If configured, PCM5122 is soft-muted before
I2S starts, set to 16-bit I2S, and left at 0 dB on both channels. I2S's existing DMA
initialization zeros its buffers. A complete prepared configuration must have been
accepted by the writer at the current rate before main-loop DAC unmute and DSP
ramp-up are allowed. Restart also requests DAC mute. Software-controlled three-wire
I2S explicitly selects BCK as the PLL reference and programs the TI ratio-32 clock
dividers for 44.1/48 kHz; missing-SCK detection is ignored while BCK, sample-rate
and PLL-lock detection remain active. Register choices follow the
[TI PCM5122 datasheet](https://www.ti.com/lit/ds/symlink/pcm5122.pdf).

With GPIOs disabled, protection is digital zeros and sample ramps; firmware cannot
control analogue power-up behaviour before the CPU runs. Verify DAC clocking, I2C
straps/pull-ups, analogue DC behaviour and startup transients at the pads before
fitting the amplifiers. Configuring I2C later requires a new build; mapping and DSP
parameters do not.

## Validation and resource use

Run `python3 scripts/test_dsp.py` for dependency-free C++11 host tests with address
and undefined-behaviour sanitizers. Tests exercise actual DSP code, the original
channel-routing helper, shell parsing and mocked Preferences restore. They cover
LR4 magnitude/phase/flat sum over multiple crossover frequencies at 32/44.1/48/96 kHz
including 3500 Hz; the 75 Hz BW4 subsonic; LR2/BW2; both preset defaults and the
tweeter delay at 44.1/48 kHz; eight PEQ responses; automatic headroom; preset
switching without transients; schema-1 and schema-2 migration; the limiter
(threshold, look-ahead latency, transparency); loudness level mapping and shelf
response; virtual-bass 2nd/3rd harmonic generation; enhancement shell commands; semantic mapping; L/R source selection before DSP; averaging;
startup/rate mismatch zeros; delays/polarity/mutes; saturation; tone on/off;
mailbox concurrency; invalid settings; defaults and tone exclusion from storage.
There was no pre-existing automated test framework. Mocks do not establish real
flash or DAC behaviour.

The ESP32 engine occupies about 2 KB of internal static RAM (`dsp status` prints
the exact size), including the limiter's 32-sample look-ahead buffers. Its two 961-sample float delay
lines and 1025-point sine table occupy a separate 11788-byte workspace allocated
once explicitly in PSRAM before source startup. There is no internal-heap fallback;
allocation failure holds output at zero. Default zero-delay programme playback does
not access the external sample buffers. The earlier all-static 12668-byte engine
exhausted internal RAM and prevented the 8192-byte Snapcast receive task from being
created on the user's board; this memory-placement fix preserves task/DMA sizes. Config is 356 bytes per preset and the stored blob 724 bytes; each prepared bank is 668 bytes.
The Snapcast routing buffer and processed output buffer each use 512 bytes of
stack; existing gain-ramp scratch space is retained. The default `rew` preset runs six
biquads/frame (HIGH LR4, LOW LR4 + BW4); the maximum, both filters at fourth order
and all sixteen PEQs enabled, is twenty-four. Bypassed PEQs cost no
filter operations. Virtual bass adds four biquads, an envelope follower and a
square root per sample; loudness two one-pole filters; the limiter a 32-entry
peak scan. `dsp load` reports the average DSP share of one core. Coefficients/trigonometry, ADC/I2C, flash and command parsing
are outside the sample loop. The audio consumer uses acquire/release publication
without locks or waits; it retains only the existing I2S write backpressure.

`dsp status` reports worst observed DSP block wall time (including preemption,
excluding I2S waits), clipped sample count, and engine size. Compare 128 frames at
48 kHz with its 2667 µs audio duration, and at 44.1 kHz with 2902 µs. This is not a
CPU-utilization measurement and must leave ample time for Opus. Measure on-board
with all filters enabled and both sources before claiming dropout-free operation.
Build results and image size are recorded in `RELEASE-NOTES.md`.

## Scope procedure before installing LM1875s

1. Leave both LM1875s unpopulated. Probe the two input pads relative to the correct
   circuit ground using equal scope probe attenuation and channel settings. Confirm
   the PCB schematic identifies which pad corresponds to PCM5122 LEFT/RIGHT. Check
   DC levels first. Capture power-up, reset and source changes with no music and
   again with music ready; reject unexpected large pulses or broadband bursts.
2. Start a continuous Snapcast or Bluetooth stream (digital silence is suitable).
   Tone generation only advances when source PCM arrives; it does not create a
   new playback task. Run `dsp preset original`, `dsp defaults`, `dsp map high-left`, `dsp master 0` with
   the pot disabled, then `dsp status`. If the pot is enabled, set it to maximum
   and confirm masterTarget=0 dB. Confirm Fs=48000 for the values below, both trims
   0, both unmuted/normal, delays 0, all PEQs bypassed, and no coefficient/DAC fault.
3. Run `dsp tone 100 -30`. RIGHT/LOW should dominate and LEFT/HIGH should be near
   the noise floor. Record LOW amplitude as its passband reference. At this level,
   the calculated HIGH leakage is below the 16-bit PCM resolution; do not infer
   exact stopband attenuation from a scope noise-floor reading.
4. Run `dsp tone 10000 -30`. LEFT/HIGH should dominate; RIGHT/LOW should be strongly
   attenuated. Record HIGH amplitude as its passband reference. Do not expect the
   two pad voltages to be identical unless the analogue paths have identical gain.
5. Run `dsp tone 2400 -30`. Each output should be approximately half its OWN
   passband reference voltage (−6.02 dB), with HIGH/LOW electrical phase aligned
   modulo 360° before any analogue inversion. The digital sum is unity magnitude;
   verify using scope math only, never physically short the DAC outputs together.
6. Run `dsp map high-right`: the HIGH/LOW frequency roles must exchange pads. Return
   to `dsp map high-left`. Test `dsp high mute on/off`, `dsp low mute on/off`, a
   `dsp high gain -6` change (approximately half voltage), and polarity inversion
   at 2.4 kHz (180° relative change). A `dsp high delay 1` adds 48 samples at 48 kHz;
   use a lower-frequency tone/phase measurement to resolve phase wrapping. Restore
   defaults between checks; use `dsp status` to verify the actual configuration.
7. Turn tone off and play distinct left-only/right-only material. In Snapcast,
   select LEFT/RIGHT through the existing companion app: only that source channel
   must feed both HIGH/LOW branches. In Bluetooth, equal L-only and R-only tests
   should give equal output levels, each 6.02 dB below identical in-phase L+R.
   Opposite-phase L/R should cancel.
8. Make a distinctive trim/map/PEQ/delay change, run `dsp save`, enable a tone and
   reboot. Confirm settings restore and tone is OFF. Try `dsp defaults` without
   saving, reboot, and confirm the saved tuning returns. End with `dsp defaults`
   and `dsp save` if those are the intended starting settings. Verify pot mute,
   smooth sweeps and maximum before fitting the amplifiers.

After REW/UMIK measurements, revisit crossover frequency, acoustic slopes,
sensitivity trims, PEQ, polarity and alignment delay. No driver response,
impedance, sensitivity, enclosure alignment or acoustic phase was assumed. This
implementation does not include fractional delay, a protection limiter, or a
standalone idle-source tone clock.
