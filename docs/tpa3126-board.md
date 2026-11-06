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

## Serial commands

```text
amp            # state, SDZ/MUTE/XSMT/FAULTZ levels, PVDD
amp clear      # re-arm after a latched fault
amp help
dsp status | dsp dac | dsp help   # unchanged
```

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
   `VOLUME_ADC_MAX` in `board_config.h` (provisional 80 / 2700). Unplug the wiper:
   output must go to mute.
6. LEDs: confirm the Wi-Fi LED blinks while connecting. If it is inverted, set
   `WIFI_STATUS_LED_ACTIVE_HIGH` / `BT_STATUS_LED_ACTIVE_HIGH` to `false`.
7. Mode button: press to switch modes. Listen and scope for pops at the restart;
   the amp must be muted and shut down before the reboot.
8. Fault path: with a dummy load, short an output briefly, or pull FAULTZ low
   through a resistor with the amp enabled. Confirm `[amp] FAULT`,
   `/api/status` → `"amplifier": {"state": "fault", "fault": true}`, then `amp clear`.
9. Check the TPA3126 FAULTZ behaviour while SDZ is low on the real part. The
   firmware ignores FAULTZ then; `amp` shows the raw level for confirmation.
10. JP1: open = tweeter series capacitor C21 in circuit (two-way, default DSP
    crossover 2400 Hz). Linked = stereo bypass; set a full-range DSP configuration
    before using it, as the firmware cannot detect JP1.

## Open items

- LED polarity depends on the front-panel harness (assumed active-high).
- Volume ADC endpoints need bench calibration.
- I2S stays at 16-bit frames with 32fs BCK (the configuration verified on the
  earlier bench board). The schematic note suggests 64fs / 32-bit slots; that
  would need new PCM5122 PLL dividers and is not done here.
- Per-driver DSP gain calibration for the 0.466 input pad and 15 W / 4 Ω target
  remains an acoustic task.
