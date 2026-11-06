#include "supply_monitor.h"

#include <Arduino.h>

#include "board_config.h"

namespace supply_monitor {
namespace {

constexpr uint32_t kPollIntervalMs = 1000;
constexpr int kSamples = 16;
constexpr float kSmoothAlpha = 0.3f;

bool initialized = false;
uint32_t lastPollMs = 0;
Status current;
bool lastLow = false;
bool lastHigh = false;

}  // namespace

void begin() {
  if (board_config::SUPPLY_SENSE_ADC_PIN < 0) {
    return;
  }
  analogReadResolution(12);
  analogSetPinAttenuation(board_config::SUPPLY_SENSE_ADC_PIN, ADC_11db);
  initialized = true;
  update(true);
  Serial.printf("[supply] PVDD sense GPIO%d x%.1f -> %.2f V\n",
                board_config::SUPPLY_SENSE_ADC_PIN,
                board_config::SUPPLY_SENSE_DIVIDER, current.voltage);
}

void update(bool force) {
  if (!initialized) {
    return;
  }
  const uint32_t now = millis();
  if (!force && now - lastPollMs < kPollIntervalMs) {
    return;
  }
  lastPollMs = now;

  uint32_t sumMv = 0;
  for (int i = 0; i < kSamples; ++i) {
    // analogReadMilliVolts applies the eFuse ADC calibration.
    sumMv += analogReadMilliVolts(board_config::SUPPLY_SENSE_ADC_PIN);
  }
  const float volts = (static_cast<float>(sumMv) / kSamples / 1000.0f) *
                      board_config::SUPPLY_SENSE_DIVIDER;
  current.voltage = current.available
                        ? current.voltage + kSmoothAlpha * (volts - current.voltage)
                        : volts;
  current.available = true;
  current.low = current.voltage < board_config::SUPPLY_MIN_VOLTS;
  current.high = current.voltage > board_config::SUPPLY_MAX_VOLTS;

  if (current.low != lastLow || current.high != lastHigh) {
    if (current.low) {
      Serial.printf("[supply] WARNING PVDD low: %.2f V (< %.1f V)\n",
                    current.voltage, board_config::SUPPLY_MIN_VOLTS);
    } else if (current.high) {
      Serial.printf("[supply] WARNING PVDD high: %.2f V (> %.1f V)\n",
                    current.voltage, board_config::SUPPLY_MAX_VOLTS);
    } else {
      Serial.printf("[supply] PVDD back in range: %.2f V\n", current.voltage);
    }
    lastLow = current.low;
    lastHigh = current.high;
  }
}

Status status() {
  return current;
}

}  // namespace supply_monitor
