#include "amp_control.h"

#include <Arduino.h>
#include <cstring>
#include <esp_system.h>

#include "board_config.h"
#include "dsp_control.h"
#include "supply_monitor.h"

namespace amp_control {
namespace {

State current = State::Off;
uint32_t stateSinceMs = 0;
uint32_t sdzHighSinceMs = 0;
uint32_t faultLowSinceMs = 0;
bool sdzHigh = false;
bool faultLowSeen = false;
bool faultLatched_ = false;
uint32_t faultCount = 0;
// Bench test: enable the amplifier without the DAC/DSP being ready.
bool testMode = false;

// Boards without amplifier control (CoolCube LM1875) set these pins to -1: the
// writes are skipped, so the same sequence just opens the DSP output gate once
// valid I2S is running.
constexpr bool kHasAmpControl = board_config::AMP_SDZ_PIN >= 0;

void writePin(int pin, int level) {
  if (pin >= 0) digitalWrite(pin, level);
}
const char *pinLevel(int pin, const char *high, const char *low) {
  if (pin < 0) return "n/a";
  return digitalRead(pin) == HIGH ? high : low;
}
void writeXsmt(bool released) {
  writePin(board_config::DAC_XSMT_PIN, released ? HIGH : LOW);
}
void writeSdz(bool enabled) {
  writePin(board_config::AMP_SDZ_PIN, enabled ? HIGH : LOW);
  if (enabled && !sdzHigh) sdzHighSinceMs = millis();
  sdzHigh = enabled;
}
void writeMute(bool muted) {
  writePin(board_config::AMP_MUTE_PIN, muted ? HIGH : LOW);
}
bool faultPinLow() {
  return board_config::AMP_FAULT_PIN >= 0 &&
         digitalRead(board_config::AMP_FAULT_PIN) == LOW;
}

void setState(State next) {
  if (next == current) return;
  current = next;
  stateSinceMs = millis();
  Serial.printf("[amp] state=%s\n", stateName());
}

// Immediate hardware safe state. Used by fault handling and the restart hook,
// where no further audio ramp is possible.
void forceSafePins() {
  writeMute(true);
  writeXsmt(false);
  writeSdz(false);
}

void enterFault() {
  dsp_control::setOutputGate(false);
  forceSafePins();
  faultLatched_ = true;
  faultLowSeen = false;
  ++faultCount;
  const auto supply = supply_monitor::status();
  Serial.printf(
      "[amp] FAULT: TPA3126 FAULTZ low on GPIO%d (count=%lu, PVDD=%.2f V). "
      "Muted and shut down; fix the cause, then send 'amp clear'.\n",
      board_config::AMP_FAULT_PIN, static_cast<unsigned long>(faultCount),
      supply.voltage);
  setState(State::Fault);
}

void shutdownHandler() {
  // Runs inside esp_restart() for every software restart path (mode switch,
  // OTA, Wi-Fi recovery). Audio has normally already been ramped to zero.
  writeXsmt(false);
  delayMicroseconds(board_config::DAC_XSMT_SHUTDOWN_US);
  writeMute(true);
  delayMicroseconds(5000);  // MUTE input has a 10k/100n (1 ms) RC filter
  writeSdz(false);
}

void printStatus() {
  const auto supply = supply_monitor::status();
  Serial.printf(
      "[amp] board=%s state=%s fault=%s faults=%lu SDZ(GPIO%d)=%s MUTE(GPIO%d)=%s "
      "XSMT(GPIO%d)=%s FAULTZ(GPIO%d)=%s dspReady=%s test=%s\n",
      board_config::BOARD_NAME, stateName(), faultLatched_ ? "LATCHED" : "none",
      static_cast<unsigned long>(faultCount),
      board_config::AMP_SDZ_PIN,
      board_config::AMP_SDZ_PIN < 0 ? "n/a" : sdzHigh ? "enabled" : "shutdown",
      board_config::AMP_MUTE_PIN, pinLevel(board_config::AMP_MUTE_PIN, "muted", "play"),
      board_config::DAC_XSMT_PIN, pinLevel(board_config::DAC_XSMT_PIN, "released", "muted"),
      board_config::AMP_FAULT_PIN,
      board_config::AMP_FAULT_PIN < 0 ? "n/a" : faultPinLow() ? "LOW(fault)" : "high(ok)",
      dsp_control::outputReady() ? "yes" : "no", testMode ? "ON" : "off");
  if (supply.available) {
    Serial.printf("[amp] PVDD=%.2f V%s\n", supply.voltage,
                  supply.low ? " LOW" : supply.high ? " HIGH" : "");
  } else {
    Serial.println("[amp] PVDD=unavailable");
  }
}

void help() {
  Serial.println("amp | amp status | amp clear | amp test on|off | amp help");
  Serial.println("  amp test on: enable SDZ and release MUTE without the DAC/stream (bench only, no speakers)");
  Serial.println("  amp clear: re-arm after a latched TPA3126 fault (FAULTZ must be high)");
}

}  // namespace

void earlyBegin() {
  // Set the output latch before enabling the driver so the pins never pulse
  // into an unsafe level. The board pull resistors already hold these states
  // while the GPIOs are still inputs.
  for (const int pin : {board_config::AMP_MUTE_PIN, board_config::AMP_SDZ_PIN,
                        board_config::DAC_XSMT_PIN}) {
    if (pin < 0) continue;
    digitalWrite(pin, pin == board_config::AMP_MUTE_PIN ? HIGH : LOW);
    pinMode(pin, OUTPUT);
  }
  forceSafePins();
  if (board_config::AMP_FAULT_PIN >= 0) {
    pinMode(board_config::AMP_FAULT_PIN, INPUT);  // external 100k pull-up
  }
  current = State::Off;
  stateSinceMs = millis();
}

void begin() {
  dsp_control::setOutputGate(false);
  if (!kHasAmpControl) {
    Serial.printf("[amp] board=%s: no amplifier control; output opens once valid I2S is running\n",
                  board_config::BOARD_NAME);
    return;
  }
  esp_register_shutdown_handler(shutdownHandler);
  Serial.printf(
      "[amp] TPA3126 SDZ=GPIO%d MUTE=GPIO%d FAULTZ=GPIO%d, PCM5122 XSMT=GPIO%d; "
      "held in shutdown until valid muted I2S is running\n",
      board_config::AMP_SDZ_PIN, board_config::AMP_MUTE_PIN,
      board_config::AMP_FAULT_PIN, board_config::DAC_XSMT_PIN);
}

void service() {
  if (faultLatched_) return;

  const uint32_t now = millis();

  // FAULTZ is only meaningful once the amplifier is enabled and settled.
  if (sdzHigh && now - sdzHighSinceMs >= board_config::AMP_FAULT_SETTLE_MS) {
    if (faultPinLow()) {
      if (!faultLowSeen) {
        faultLowSeen = true;
        faultLowSinceMs = now;
      } else if (now - faultLowSinceMs >= board_config::AMP_FAULT_DEBOUNCE_MS) {
        enterFault();
        return;
      }
    } else {
      faultLowSeen = false;
    }
  } else {
    faultLowSeen = false;
  }

  const bool ready = testMode || dsp_control::outputReady();
  switch (current) {
    case State::Off:
      if (ready) {
        writeXsmt(true);
        setState(State::DacReleased);
      }
      break;
    case State::DacReleased:
      if (!ready) {
        writeXsmt(false);
        setState(State::Off);
      } else if (now - stateSinceMs >= board_config::AMP_XSMT_TO_SDZ_MS) {
        writeSdz(true);
        setState(State::Enabled);
      }
      break;
    case State::Enabled:
      if (ready && now - stateSinceMs >= board_config::AMP_SDZ_TO_UNMUTE_MS) {
        writeMute(false);
        dsp_control::setOutputGate(true);  // engine ramps master up over 20 ms
        setState(State::Playing);
      } else if (!ready) {
        stateSinceMs = now;  // restart the unmute wait once audio is valid again
      }
      break;
    case State::Playing:
      if (!ready) {
        // Output invalid (format/rate change, DSP fault): mute but stay enabled.
        dsp_control::setOutputGate(false);
        writeMute(true);
        setState(State::Enabled);
      }
      break;
    case State::Fault:
      break;
  }
}

void shutdown() {
  if (current == State::Off && !sdzHigh) return;
  dsp_control::setOutputGate(false);
  if (current == State::Playing) delay(25);  // let the 20 ms master ramp finish
  writeXsmt(false);
  delayMicroseconds(board_config::DAC_XSMT_SHUTDOWN_US);
  writeMute(true);
  delay(5);
  writeSdz(false);
  if (!faultLatched_) setState(State::Off);
}

void command(char *line) {
  char *context = nullptr;
  char *tokens[4] = {};
  unsigned n = 0;
  for (char *s = strtok_r(line, " \t", &context); s && n < 4;
       s = strtok_r(nullptr, " \t", &context)) {
    tokens[n++] = s;
  }
  if (n == 0 || strcmp(tokens[0], "amp") != 0) {
    Serial.println("[amp] expected 'amp'; use amp help");
    return;
  }
  if (n == 1 || (n == 2 && strcmp(tokens[1], "status") == 0)) {
    printStatus();
    return;
  }
  if (n == 2 && strcmp(tokens[1], "help") == 0) {
    help();
    return;
  }
  if (n == 3 && strcmp(tokens[1], "test") == 0 &&
      (strcmp(tokens[2], "on") == 0 || strcmp(tokens[2], "off") == 0)) {
    if (strcmp(tokens[2], "on") == 0) {
      if (faultLatched_) {
        Serial.println("[amp] fault latched; 'amp clear' first");
        return;
      }
      testMode = true;
      Serial.println("[amp] TEST MODE ON: enabling without DAC/stream. No speakers.");
    } else {
      testMode = false;
      shutdown();
      Serial.println("[amp] test mode off; amplifier shut down");
    }
    return;
  }
  if (n == 2 && strcmp(tokens[1], "clear") == 0) {
    if (!faultLatched_) {
      Serial.println("[amp] no latched fault");
      return;
    }
    if (faultPinLow()) {
      Serial.println("[amp] FAULTZ still low; fault cause not cleared, staying shut down");
      return;
    }
    faultLatched_ = false;
    Serial.println("[amp] fault cleared; restarting startup sequence");
    setState(State::Off);
    return;
  }
  Serial.println("[amp] unknown command; use amp help");
}

State state() { return current; }

const char *stateName() {
  switch (current) {
    case State::Off: return "off";
    case State::DacReleased: return "dac-released";
    case State::Enabled: return "enabled-muted";
    case State::Playing: return "playing";
    case State::Fault: return "fault";
  }
  return "unknown";
}

bool faultLatched() { return faultLatched_; }

}  // namespace amp_control
