#pragma once

#include <Arduino.h>

// Two boards build from this source; pick one with a PlatformIO environment:
//   esp32-wrover-ie-n16r8  TPA3126 + PCM5122 active-speaker PCB (default)
//   coolcube-lm1875        CoolCube LM1875 PCB (-DBOARD_COOLCUBE_LM1875)
#if defined(BOARD_COOLCUBE_LM1875)

// CoolCube LM1875 PCB (KiCad project CoolCubeLM1875): ESP32-WROVER-IE-N16R8,
// PCM5122, two LM1875 amplifiers. Pins are the ones the firmware on `main`
// used on this board. There is no amplifier control, XSMT line or supply sense.
namespace board_config {

static constexpr char BOARD_NAME[] = "CoolCube LM1875";
static constexpr char BOARD_ID[] = "coolcube-lm1875";

// ---------- I2S to PCM5122 ----------
static constexpr int I2S_BCLK_PIN = 26;
static constexpr int I2S_LRCLK_PIN = 25;
static constexpr int I2S_DOUT_PIN = 13;
// No MCLK line: the PCM5122 PLL is referenced to BCK.

// ---------- PCM5122 control ----------
static constexpr int PCM5122_I2C_SDA_PIN = 21;
static constexpr int PCM5122_I2C_SCL_PIN = 22;
static constexpr uint8_t PCM5122_I2C_ADDRESS = 0x4C;  // ADR1=LOW, ADR2=LOW
// XSMT is not wired to a GPIO on this board.
static constexpr int DAC_XSMT_PIN = -1;
// Board routing: PCM5122 OUTL/OUTR feed the two LM1875s. The DSP default
// (HIGH = left) applies; change it with `dsp map` if the wiring differs.

// ---------- Amplifier control: none (LM1875s are always on) ----------
static constexpr int AMP_SDZ_PIN = -1;
static constexpr int AMP_MUTE_PIN = -1;
static constexpr int AMP_FAULT_PIN = -1;
static constexpr uint32_t AMP_SDZ_TO_UNMUTE_MS = 0;
static constexpr uint32_t AMP_XSMT_TO_SDZ_MS = 0;
static constexpr uint32_t AMP_FAULT_SETTLE_MS = 0;
static constexpr uint32_t AMP_FAULT_DEBOUNCE_MS = 0;
static constexpr uint32_t DAC_XSMT_SHUTDOWN_US = 0;

// ---------- Supply sense: none ----------
static constexpr int SUPPLY_SENSE_ADC_PIN = -1;
static constexpr float SUPPLY_SENSE_DIVIDER = 1.0f;
static constexpr float SUPPLY_MIN_VOLTS = 0.0f;
static constexpr float SUPPLY_MAX_VOLTS = 0.0f;

// ---------- Volume potentiometer ----------
static constexpr int VOLUME_ADC_PIN = 35;  // IO35, pot wiper (ADC1 input)
// Provisional raw 12-bit endpoints; calibrate from the [dsp-pot] serial log.
static constexpr int VOLUME_ADC_MIN = 0;
static constexpr int VOLUME_ADC_MAX = 4095;
static constexpr float VOLUME_MIN_DB = -60.0f;

// ---------- Mode button (momentary switch to GND) ----------
// IO34 (net /BTN, J4 pin 6). IO34 is input-only with no internal pulls;
// R47 10K to 3V3 is the pull-up.
static constexpr int BOOT_MODE_BUTTON_PIN = 34;
static constexpr bool BOOT_MODE_BUTTON_USE_PULLUP = true;
static constexpr int BOOT_MODE_BUTTON_ACTIVE_LEVEL = LOW;

// ---------- Status LEDs: common-anode RGB, the GPIO sinks current ----------
static constexpr int WIFI_STATUS_LED_PIN = 32;
static constexpr bool WIFI_STATUS_LED_ACTIVE_HIGH = false;
static constexpr int BT_STATUS_LED_PIN = 33;
static constexpr bool BT_STATUS_LED_ACTIVE_HIGH = false;
static constexpr int LOW_BATTERY_LED_PIN = 14;
static constexpr bool LOW_BATTERY_LED_ACTIVE_HIGH = false;

static constexpr int MODE_STATUS_LED_PIN = WIFI_STATUS_LED_PIN;
static constexpr bool MODE_STATUS_LED_ACTIVE_HIGH = WIFI_STATUS_LED_ACTIVE_HIGH;

// ---------- INA236 battery monitor: not fitted (GPIO21 is the DAC SDA) ----------
static constexpr bool BATTERY_MONITOR_ENABLED = false;
static constexpr int BATTERY_I2C_SDA_PIN = 21;
static constexpr int BATTERY_I2C_SCL_PIN = 19;

}  // namespace board_config

#else  // TPA3126 + PCM5122 board

// Dedicated pin map for the TPA3126 + PCM5122 active-speaker PCB
// (KiCad project Kicadprojects/TPA3126, schematic revision 2026-10-23).
// Every assignment below was taken from the exported board netlist. This build
// is NOT compatible with the earlier bench wiring: GPIO23 is now the amplifier
// MUTE line and GPIO35 is the amplifier fault input.
namespace board_config {

static constexpr char BOARD_NAME[] = "TPA3126";
static constexpr char BOARD_ID[] = "tpa3126";

// ---------- I2S to PCM5122 (22R series resistors R4/R5/R9 on the board) ----------
static constexpr int I2S_BCLK_PIN = 26;   // module pin 11 -> PCM5122 BCK
static constexpr int I2S_LRCLK_PIN = 25;  // module pin 10 -> PCM5122 LRCK
static constexpr int I2S_DOUT_PIN = 13;   // module pin 16 -> PCM5122 DIN
// No MCLK line: PCM5122 SCK is tied to GND and its PLL is referenced to BCK.

// ---------- PCM5122 control ----------
static constexpr int PCM5122_I2C_SDA_PIN = 21;  // 4k7 pull-up R33
static constexpr int PCM5122_I2C_SCL_PIN = 19;  // 4k7 pull-up R31
static constexpr uint8_t PCM5122_I2C_ADDRESS = 0x4C;  // ADR1=ADR2=GND, MODE1=0, MODE2=1
// XSMT: 10k pull-down R32 keeps the DAC hardware-muted until firmware drives it HIGH.
static constexpr int DAC_XSMT_PIN = 18;
// Board routing: PCM5122 OUTL -> TPA3126 left bridge -> tweeter / J17,
//                PCM5122 OUTR -> TPA3126 right bridge -> woofer / J16.
// The DSP default (HIGH = left) matches this routing.

// ---------- TPA3126 control ----------
// SDZ: GPIO27 -> 10k/100n -> SDZ, 100k pull-down. LOW = shutdown (default), HIGH = enabled.
static constexpr int AMP_SDZ_PIN = 27;
// MUTE: GPIO23 -> 10k/100n -> MUTE, 100k pull-up. HIGH = mute (default), LOW = play.
static constexpr int AMP_MUTE_PIN = 23;
// FAULTZ: open drain with 100k pull-up to 3V3, input-only GPIO35. LOW = fault.
static constexpr int AMP_FAULT_PIN = 35;
// TI: wait at least 50 ms after SDZ goes high before releasing MUTE.
static constexpr uint32_t AMP_SDZ_TO_UNMUTE_MS = 60;
// Delay between releasing DAC XSMT and enabling the amplifier.
static constexpr uint32_t AMP_XSMT_TO_SDZ_MS = 10;
// Ignore FAULTZ until the amplifier has been enabled this long.
static constexpr uint32_t AMP_FAULT_SETTLE_MS = 100;
// FAULTZ must read LOW for this long before a fault is latched.
static constexpr uint32_t AMP_FAULT_DEBOUNCE_MS = 5;
// PCM5122 XSMT shutdown hold: >= 150/fs + 0.2 ms (3.6 ms at 44.1 kHz).
static constexpr uint32_t DAC_XSMT_SHUTDOWN_US = 5000;

// ---------- PVDD supply sense ----------
// R27 100k / R28 10k divider from PVDD to SENSOR_VP (GPIO36, ADC1_CH0), 100n filter.
static constexpr int SUPPLY_SENSE_ADC_PIN = 36;
static constexpr float SUPPLY_SENSE_DIVIDER = (100.0f + 10.0f) / 10.0f;
static constexpr float SUPPLY_MIN_VOLTS = 11.0f;   // board is specified for 12-16 V DC
static constexpr float SUPPLY_MAX_VOLTS = 16.5f;   // D2 SMBJ16A standoff is 16 V

// ---------- Volume potentiometer (J2 pin 3) ----------
// Wiper -> R39 10k -> GPIO34 (ADC1_CH6), R41 22k + C58 100n to GND.
// Full travel reaches about 2.27 V; an open wiper is pulled to 0 V (mute).
static constexpr int VOLUME_ADC_PIN = 34;
// Provisional raw 12-bit endpoints at 11 dB attenuation. Calibrate on the bench
// from the [dsp-pot] serial log with the pot at each end stop.
static constexpr int VOLUME_ADC_MIN = 80;
// Measured 2026-11-28: ~0 at the bottom stop, 2680-2690 at the top stop.
static constexpr int VOLUME_ADC_MAX = 2680;
// Pot travel maps linearly in dB from this level (just above the 2% mute zone)
// to 0 dB. -60 dB left the bottom third nearly inaudible; -45 dB spreads the
// useful range over more of the travel.
static constexpr float VOLUME_MIN_DB = -45.0f;

// ---------- Mode button (J2 pin 2 -> GND) ----------
// GPIO22 with external 10k pull-up R35. Cold boot always starts in Snapclient
// mode; pressing the button while running toggles mode and reboots.
static constexpr int BOOT_MODE_BUTTON_PIN = 22;
static constexpr bool BOOT_MODE_BUTTON_USE_PULLUP = true;
static constexpr int BOOT_MODE_BUTTON_ACTIVE_LEVEL = LOW;

// ---------- Status LEDs (off-board via J2, 1k series resistors R7/R8) ----------
// J2 pin 8 = Wi-Fi LED drive, pin 6 = BT LED drive, pins 5/7 = GND.
// Assumed GPIO -> 1k -> LED anode, cathode -> J2 GND (active high).
// Confirm against the front-panel harness; flip these if it is common-anode.
static constexpr int WIFI_STATUS_LED_PIN = 32;
static constexpr bool WIFI_STATUS_LED_ACTIVE_HIGH = true;
static constexpr int BT_STATUS_LED_PIN = 33;
static constexpr bool BT_STATUS_LED_ACTIVE_HIGH = true;
// No low-battery LED on this board.
static constexpr int LOW_BATTERY_LED_PIN = -1;
static constexpr bool LOW_BATTERY_LED_ACTIVE_HIGH = true;

// Backward-compatible aliases for older code/docs that refer to the single
// status LED. The Wi-Fi LED is the normal Snapclient-mode status indicator.
static constexpr int MODE_STATUS_LED_PIN = WIFI_STATUS_LED_PIN;
static constexpr bool MODE_STATUS_LED_ACTIVE_HIGH = WIFI_STATUS_LED_ACTIVE_HIGH;

// ---------- INA236 battery monitor ----------
// Not fitted: this board is mains/DC powered and uses the PVDD divider above.
static constexpr bool BATTERY_MONITOR_ENABLED = false;
static constexpr int BATTERY_I2C_SDA_PIN = -1;
static constexpr int BATTERY_I2C_SCL_PIN = -1;

}  // namespace board_config

#endif
