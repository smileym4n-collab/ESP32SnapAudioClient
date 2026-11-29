#include "mode_switch_controller.h"

#include <esp_system.h>
#include <string.h>
#include <strings.h>

#include "amp_control.h"
#include "board_config.h"
#include "dsp_control.h"
#include "boot_mode_selector.h"

namespace {

app_config::OperatingMode oppositeMode(app_config::OperatingMode mode) {
  return mode == app_config::OperatingMode::Snapclient
             ? app_config::OperatingMode::Bluetooth
             : app_config::OperatingMode::Snapclient;
}

}  // namespace

void ModeSwitchController::begin(app_config::OperatingMode currentMode) {
  currentMode_ = currentMode;
  pinMode(board_config::BOOT_MODE_BUTTON_PIN,
          board_config::BOOT_MODE_BUTTON_USE_PULLUP ? INPUT_PULLUP : INPUT_PULLDOWN);
  printSerialHelp();
}

void ModeSwitchController::setRuntimeMode(RuntimeMode *runtimeMode) {
  runtimeMode_ = runtimeMode;
}

void ModeSwitchController::update() {
  processSerialInput();

  const bool buttonActive = isButtonActive();

  if (!buttonWasReleasedAfterBoot_) {
    if (!buttonActive) {
      buttonWasReleasedAfterBoot_ = true;
      Serial.println("[button] mode switch armed after initial release");
    }
    return;
  }

  if (!buttonActive) {
    pressedSinceMs_ = 0;
    pressHandled_ = false;
    return;
  }

  if (pressHandled_) {
    return;
  }

  if (pressedSinceMs_ == 0) {
    pressedSinceMs_ = millis();
    return;
  }

  if (millis() - pressedSinceMs_ < app_config::MODE_SWITCH_DEBOUNCE_MS) {
    return;
  }

  pressHandled_ = true;
  requestModeToggle();
}

bool ModeSwitchController::isButtonActive() const {
  return digitalRead(board_config::BOOT_MODE_BUTTON_PIN) ==
         board_config::BOOT_MODE_BUTTON_ACTIVE_LEVEL;
}

void ModeSwitchController::requestModeToggle() {
  const auto nextMode = oppositeMode(currentMode_);
  requestModeChange(nextMode, "button");
}

void ModeSwitchController::processSerialInput() {
  // Every command is a whole line, acted on only at Enter. A typo such as
  // "sp low ..." is reported as unknown instead of its letters being read as
  // one-key mode switches ('s', 'b', 't'), which used to reboot the board.
  while (Serial.available() > 0) {
    const int value = Serial.read();
    if (value < 0) return;
    const char c = static_cast<char>(value);
    if (c == '\r' || c == '\n') {
      line_[lineLength_] = 0;
      if (lineOverflow_) Serial.println("[serial] line too long; discarded");
      else dispatchSerialLine(line_);
      lineLength_ = 0;
      lineOverflow_ = false;
      // A mode change restarts the board; leave the rest of the input alone.
      continue;
    }
    if (c == '\b' || c == 127) {
      if (lineLength_) --lineLength_;
    } else if (lineLength_ < sizeof(line_)-1) {
      line_[lineLength_++] = c;
    } else {
      lineOverflow_ = true;
    }
  }
}

void ModeSwitchController::dispatchSerialLine(char *line) {
  while (*line == ' ' || *line == '\t') ++line;
  size_t length = strlen(line);
  while (length && (line[length-1] == ' ' || line[length-1] == '\t')) line[--length] = 0;
  if (!length) return;

  auto startsWith = [&](const char *name) {
    const size_t n = strlen(name);
    return strncasecmp(line, name, n) == 0 && (line[n] == 0 || line[n] == ' ' || line[n] == '\t');
  };
  auto is = [&](const char *name) { return strcasecmp(line, name) == 0; };

  if (startsWith("dsp")) dsp_control::command(line);
  else if (startsWith("amp")) amp_control::command(line);
  else if (is("b") || is("bt") || is("bluetooth"))
    requestModeChange(app_config::OperatingMode::Bluetooth, "serial");
  else if (is("s") || is("snap") || is("snapclient"))
    requestModeChange(app_config::OperatingMode::Snapclient, "serial");
  else if (is("t") || is("toggle")) requestModeToggle();
  else if (is("h") || is("?") || is("help")) printSerialHelp();
  else {
    Serial.printf("[serial] unknown command '%s' (nothing changed)\n", line);
    printSerialHelp();
  }
}

void ModeSwitchController::printSerialHelp() const {
  Serial.println("[serial] DSP commands: dsp help (newline terminated)");
  Serial.println("[serial] amplifier commands: amp | amp clear | amp help (newline terminated)");
  Serial.println("[serial] mode commands (then Enter): b -> Bluetooth, s -> Snapclient, t -> toggle, ? -> help");
}

void ModeSwitchController::requestModeChange(app_config::OperatingMode nextMode,
                                             const char *source) {
  if (nextMode == currentMode_) {
    Serial.printf("[%s] already in %s mode\n",
                  source,
                  app_config::operatingModeName(nextMode));
    return;
  }

  requestOperatingModeOnNextRestart(nextMode);

  if (source != nullptr && strcmp(source, "button") == 0) {
    Serial.printf("[button] pressed on GPIO%d -> rebooting into %s mode\n",
                  board_config::BOOT_MODE_BUTTON_PIN,
                  app_config::operatingModeName(nextMode));
  } else {
    Serial.printf("[%s] rebooting into %s mode\n",
                  source != nullptr ? source : "mode",
                  app_config::operatingModeName(nextMode));
  }

  if (runtimeMode_ != nullptr) {
    Serial.println("[audio] fading to mute before restart");
    runtimeMode_->prepareForRestart();
  }

  delay(app_config::MODE_SWITCH_RESTART_DELAY_MS);
  ESP.restart();
}
