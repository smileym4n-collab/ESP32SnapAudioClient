/*
  Project: ESP32 audio client (SnapApp channel control API)
  Version: 2.4.0
  Framework: Arduino (PlatformIO)

  Boards (pick with the PlatformIO environment; pins in include/board_config.h):
    esp32-wrover-ie-n16r8  TPA3126 + PCM5122 active-speaker PCB (below)
    coolcube-lm1875        CoolCube LM1875 PCB: PCM5122 SDA 21 / SCL 22, pot GPIO35,
                           button GPIO23, LEDs GPIO32/33/14 (active low), no amp control

  TPA3126 board pin map:
    GPIO26 -> PCM5122 BCK        GPIO25 -> PCM5122 LRCK    GPIO13 -> PCM5122 DIN
    GPIO21 -> PCM5122 SDA        GPIO19 -> PCM5122 SCL     GPIO18 -> PCM5122 XSMT
    GPIO27 -> TPA3126 SDZ (HIGH = enabled)
    GPIO23 -> TPA3126 MUTE (HIGH = mute)
    GPIO35 <- TPA3126 FAULTZ (LOW = fault)
    GPIO36 <- PVDD / 11 supply sense
    GPIO34 <- Volume pot wiper (J2 pin 3)
    GPIO22 <- Mode button (J2 pin 2, active low, 10k pull-up)
    GPIO32 -> Wi-Fi status LED (J2 pin 8)
    GPIO33 -> Bluetooth status LED (J2 pin 6)

  Notes:
  - Cold boot always starts in Snapclient mode.
  - Press the runtime mode button to reboot into the other mode.
  - Snapclient mode exposes a local HTTP control API on port 8080.
  - Snapclient mode blinks the Wi-Fi LED while connecting and keeps it solid once connected.
  - Bluetooth mode blinks the BT LED while waiting for a source.
  - Wi-Fi and Snapserver settings are in include/snapclient_config.h.
  - Hardware pin assignments are in include/board_config.h.
*/

#include "AudioTools/AudioLibs/MemoryManager.h"

#include "amp_control.h"
#include "bluetooth_mode.h"
#include "dsp_control.h"
#include "loop_watch.h"
#include "boot_mode_selector.h"
#include "board_config.h"
#include "mode_led_controller.h"
#include "mode_switch_controller.h"
#include "runtime_mode.h"
#include "snapclient_config.h"
#include "snapclient_mode.h"
#include "supply_monitor.h"

namespace {

audio_tools::MemoryManager gMemoryManager;
SnapclientMode gSnapclientMode;
BluetoothMode gBluetoothMode;
ModeLedController gModeLed;
ModeSwitchController gModeSwitch;
RuntimeMode *gActiveMode = nullptr;

void configurePsramAllocator() {
  if (!psramFound()) {
    Serial.println("[psram] not detected");
    return;
  }

  gMemoryManager.begin(app_config::PSRAM_ALLOC_THRESHOLD_BYTES);
  Serial.printf("[psram] size=%lu bytes, free=%lu bytes\n",
                static_cast<unsigned long>(ESP.getPsramSize()),
                static_cast<unsigned long>(ESP.getFreePsram()));
}

}  // namespace

void setup() {
  // Hold the amplifier in shutdown, muted, with the DAC hardware-muted before
  // anything else runs.
  amp_control::earlyBegin();
  loop_watch::begin();
  Serial.begin(app_config::SERIAL_BAUD);
  delay(200);

  gModeLed.begin();
  setCpuFrequencyMhz(app_config::CPU_FREQ_MHZ);

  Serial.printf("\n[boot] %s\n", app_config::PROJECT_TITLE);
  Serial.printf("[version] %s\n", app_config::FIRMWARE_VERSION);
  Serial.printf("[target] %s board=%s\n", app_config::TARGET_MODULE,
                board_config::BOARD_NAME);
  Serial.printf("[cpu] %u MHz, chip %s rev %u\n", getCpuFrequencyMhz(), ESP.getChipModel(),
                static_cast<unsigned>(ESP.getChipRevision()));
  configurePsramAllocator();

  const auto selectedMode = detectOperatingMode();
  dsp_control::begin(selectedMode == app_config::OperatingMode::Bluetooth);
  amp_control::begin();
  supply_monitor::begin();
  gActiveMode = selectedMode == app_config::OperatingMode::Snapclient
                    ? static_cast<RuntimeMode *>(&gSnapclientMode)
                    : static_cast<RuntimeMode *>(&gBluetoothMode);

  Serial.printf("[boot] selected mode=%s\n", gActiveMode->name());
  Serial.printf("[led] wifi=GPIO%d blink connecting/solid connected, bt=GPIO%d blink waiting/solid connected\n",
                board_config::WIFI_STATUS_LED_PIN,
                board_config::BT_STATUS_LED_PIN);
  Serial.printf("[button] pin=%d, press while running to toggle mode and reboot\n",
                board_config::BOOT_MODE_BUTTON_PIN);
  if (board_config::SUPPLY_SENSE_ADC_PIN >= 0) {
    Serial.printf("[battery] INA236 not fitted on this board; PVDD sense on GPIO%d\n",
                  board_config::SUPPLY_SENSE_ADC_PIN);
  } else {
    Serial.println("[battery] INA236 not fitted; no supply sense on this board");
  }
  Serial.println("[serial] commands are lines ending in Enter: b, s, t, ?, amp ..., dsp ...");
  gModeLed.setMode(selectedMode);
  gModeSwitch.begin(selectedMode);
  gModeSwitch.setRuntimeMode(gActiveMode);

  if (!gActiveMode->begin()) {
    Serial.println("[boot] mode start failed, restarting...");
    delay(app_config::RESTART_DELAY_MS);
    ESP.restart();
  }
}

void loop() {
  loop_watch::stage("led");
  if (gActiveMode != nullptr) {
    gModeLed.setBluetoothClientConnected(gActiveMode->bluetoothClientConnected());
    gModeLed.setWifiConnected(gActiveMode->wifiConnected());
    gModeLed.setLowBatteryWarningActive(gActiveMode->lowBatteryWarningActive());
  }
  gModeLed.update();
  loop_watch::stage("serial/button");
  gModeSwitch.update();
  loop_watch::stage("dsp");
  dsp_control::service();
  loop_watch::stage("amp");
  amp_control::service();
  loop_watch::stage("supply");
  supply_monitor::update();

  if (gActiveMode != nullptr) {
    loop_watch::stage("mode");
    gActiveMode->loop();
  } else {
    delay(100);
  }
}
