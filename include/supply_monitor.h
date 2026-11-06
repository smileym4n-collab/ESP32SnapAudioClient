#pragma once

// PVDD supply voltage sense on the TPA3126 board (R27/R28 divider -> GPIO36).
namespace supply_monitor {

struct Status {
  bool available = false;
  float voltage = 0.0f;
  bool low = false;
  bool high = false;
};

void begin();
void update(bool force = false);
Status status();

}  // namespace supply_monitor
