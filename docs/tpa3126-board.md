# TPA3126 + PCM5122 board — firmware notes and bring-up

Branch: `tpa3126`. Source of truth for the wiring: the KiCad project
`Kicadprojects/TPA3126`, netlist export of 2026-10-23
(`review/revisions/preorder-corrections-2026-10-23/after.xml`). All pin
assignments are in [include/board_config.h](../include/board_config.h).

> This build drives GPIO23 as the amplifier MUTE output and reads GPIO35 as the
> amplifier fault input. Do not flash it onto the earlier bench board (GPIO23 was
> the mode button there), and do not flash an older build onto this board.
> `/api/status` reports `"hardware": "tpa3126"` so a companion app can check the
> target before OTA.

## What changed from the previous bench firmware

| Function | Previous build | TPA3126 board |
| --- | --- | --- |
| PCM5122 SCL | GPIO22 | GPIO19 |
| Volume pot | GPIO35, 0–4095 | GPIO34, provisional 80–2700 (R39/R41 divider, ~2.27 V full travel) |
| Mode button | GPIO23 | GPIO22 (J2 pin 2, 10k pull-up) |
| Low-battery LED | GPIO14 | not fitted |
| INA236 | disabled | not fitted; PVDD sense on GPIO36 instead |
| Status LEDs | active-low | assumed active-high (off-board via J2, 1k series) |
| DAC XSMT | — | GPIO18 output |
| Amp SDZ / MUTE / FAULTZ | — | GPIO27 / GPIO23 / GPIO35 |

Unchanged: I2S on GPIO26/25/13 with no MCLK, PCM5122 3-wire BCK-PLL setup at
`0x4C`, the DSP crossover (HIGH = LEFT = tweeter/J17, LOW = RIGHT = woofer/J16),
Snapcast/Bluetooth modes, the HTTP API and OTA.

## Amplifier sequencing (`src/amp_control.cpp`)

The sequence follows the schematic's SAFE STARTUP / FAULT notes.

1. **Reset / boot:** the board pull resistors hold SDZ low, MUTE high and XSMT
   low. `amp_control::earlyBegin()` is the first call in `setup()` and drives the
   same levels.
2. **DAC ready:** once the PCM5122 is configured, the DSP coefficients are valid,
   I2S is running and the DAC soft mute has been released
   (`dsp_control::outputReady()`):
   XSMT HIGH → 10 ms → SDZ HIGH → 60 ms (TI minimum 50 ms) → MUTE LOW → the DSP
   output gate opens and the engine ramps the master level up over 20 ms.
3. **Output becomes invalid** (format/rate change, DSP error): MUTE goes HIGH and
   the gate closes. The amp stays enabled and unmutes again after 60 ms of valid
   output.
4. **Restart** (mode button, OTA, Wi-Fi recovery, stall recovery): audio fades,
   then gate closed → XSMT LOW → 5 ms → MUTE HIGH → 5 ms → SDZ LOW, while the I2S
   clocks are still running. A registered `esp_restart()` shutdown handler repeats
   the hardware part for any restart path that bypasses the fade.
5. **Fault:** FAULTZ is only checked once SDZ has been high for 100 ms. If it
   stays LOW for 5 ms, the firmware immediately drives MUTE HIGH, XSMT LOW and SDZ
   LOW, latches the fault and logs `[amp] FAULT ...` with the PVDD voltage. There
   is no automatic retry. After you fix the cause, send `amp clear` on the serial
   console; it is refused while FAULTZ is still low.

A crash or watchdog reset releases the GPIOs, and the board pull resistors then
return the amplifier to shutdown, muted.

## PCM5122 control bus (software I2C)

The PCM5122 is driven by a bit-banged open-drain I2C master
([src/soft_i2c.cpp](../src/soft_i2c.cpp)) at 50 kHz, not the ESP32 I2C peripheral.
During bring-up the peripheral timed out on every data transfer and then held
SDA/SCL low itself, which hid the real fault. The software driver detaches the
pads from any peripheral, clocks a stuck bus free, checks every ACK, retries
each register write three times, and on failure reports the byte, bit and line
levels.

On SCL, the board routes ~35 mm beside LRCK at 0.2 mm on B.Cu and ~11 mm over
BCK on In2, with the only ground plane on In1. Keep I2C traffic to boot-time
setup where possible, and route I2C away from I2S over solid ground on the next
revision.

## Serial commands

```text
amp            # state, SDZ/MUTE/XSMT/FAULTZ levels, PVDD
amp clear      # re-arm after a latched fault
amp help
dsp status | dsp dac | dsp help
dsp scan       # idle SDA/SCL levels + address scan (also with pins swapped)
dsp i2ctest    # probe, write and read the PCM5122 at 50 kHz and 10 kHz with per-byte results
dsp dac init   # retry PCM5122 setup without rebooting
```

## Power-up order (protects the DAC)

Power the board from J1 **before** connecting the serial adapter to J3, and
disconnect the adapter before removing power. The adapter's TX line powers the
ESP32 3V3 rail, which feeds the I2C pull-ups into an unpowered PCM5122. Do not
power the board from J3 pin 4.

## Bench bring-up checklist

Do these with **no speakers connected** (or dummy loads) first.

1. Power from a current-limited 12–16 V supply. Confirm the boot log shows
   `[target] ... board=TPA3126`, `[supply] PVDD ... V` close to the supply voltage,
   and `[dsp] PCM5122 ACK address=0x4C SDA=21 SCL=19`.
2. Before Wi-Fi/Bluetooth audio starts, `amp` must report `state=off`, SDZ
   shutdown, MUTE muted, XSMT muted.
3. Start a stream. Watch `[amp] state=dac-released` → `enabled-muted` → `playing`.
   On a scope, check SDZ rises ≥ 50 ms before MUTE falls.
4. `dsp dac` should show power state 5 (run) and the analogue-mute monitor
   released once XSMT is high.
5. Pot: read `[dsp-pot]` raw values at both end stops and set `VOLUME_ADC_MIN` /
   `VOLUME_ADC_MAX` in `board_config.h` (80 / 2680; measured 2026-11-28: ~0 at the bottom stop, 2680-2690 at the top). Unplug the wiper:
   output must go to mute.
6. LEDs: confirm the Wi-Fi LED blinks while connecting. If it is inverted, set
   `WIFI_STATUS_LED_ACTIVE_HIGH` / `BT_STATUS_LED_ACTIVE_HIGH` to `false`.
7. Mode button: press to switch modes. Listen and scope for pops at the restart;
   the amp must be muted and shut down before the reboot.
8. Fault path: with a dummy load, short an output briefly, or pull FAULTZ low
   through a resistor with the amp enabled. Confirm `[amp] FAULT`,
   `/api/status` → `"amplifier": {"state": "fault", "fault": true}`, then `amp clear`.
9. TPA3126 FAULTZ reads LOW while SDZ is low on this board (observed
   2026-11-10). The firmware ignores it until SDZ has been high for 100 ms; with
   the amplifier enabled, FAULTZ stayed high and no fault latched.
10. JP1: open = tweeter series capacitor C21 (47 µF) in circuit (two-way, default
    DSP `rew` preset: 3500 Hz LR4). With a 4 Ω tweeter C21 is a first-order
    high-pass near 850 Hz, which shifts the tweeter phase at the crossover;
    re-measure the alignment on this board. Linked = stereo bypass; set a full-range DSP configuration
    before using it, as the firmware cannot detect JP1.

## Bench results (2026-11-10)

- Boot, Wi-Fi, Snapclient, PVDD sense (13.8 V on a bench supply) and the volume
  pot (raw 0 to ~2690 over full travel) work.
- PCM5122 I2C failed until the U2 solder joints were reflowed and cleaned: SDA
  and then SCL were held at 0.3–1 V by residue or a near-bridge around pins
  10–13. Afterwards the DAC acknowledged at `0x4C` and configured at boot.
- With a stream playing, the sequence ran `dac-released` → `enabled-muted`
  (+16 ms) → `playing` (+111 ms). `dsp dac` reported PLL on, BCK ratio 32,
  analogue mute released and power state 5 (run).
- Not yet checked: real drivers, scope timing, pop-free restart, fault
  injection, LED polarity, mode button.

## Open items

- LED polarity depends on the front-panel harness (assumed active-high).
- Level: the R12/R13 pad (1.2k/1.5k, 0.556 into the TPA3126's 60 kOhm input at 20 dB gain; GAIN/SLV 5.6 kOhm to GND, master) gives ~11.7 Vrms at digital full scale, past the ~9 Vrms bridge clip point at 14.4 V PVDD. Full pot reaches 0 dBFS (see `dsp load` output peak), so more loudness needs a higher PVDD, and then more amplifier gain or less pad.
- I2S stays at 16-bit frames with 32fs BCK (the configuration verified on the
  earlier bench board). The schematic note suggests 64fs / 32-bit slots; that
  would need new PCM5122 PLL dividers and is not done here.
- Per-driver DSP gain calibration for the 0.466 input pad and 15 W / 4 Ω target
  remains an acoustic task.
