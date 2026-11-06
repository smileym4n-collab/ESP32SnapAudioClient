#pragma once

#include <stdint.h>

// TPA3126 amplifier + PCM5122 XSMT sequencing for the TPA3126 board.
//
// Startup (per board schematic notes):
//   rails settle -> ESP32 boots with SDZ low, MUTE high, XSMT low
//   -> PCM5122 configured muted, valid I2S running (dsp_control::outputReady)
//   -> release XSMT -> enable SDZ -> wait >= 50 ms -> release MUTE -> ramp volume.
// Shutdown: ramp down -> XSMT low (>= 150/fs + 0.2 ms) -> MUTE high -> SDZ low.
// Fault:    FAULTZ low -> mute + shutdown immediately, latch and log. No automatic
//           retry; `amp clear` re-arms only once FAULTZ has gone high again.
namespace amp_control {

enum class State : uint8_t { Off, DacReleased, Enabled, Playing, Fault };

// Drive the safe default levels. Call first thing in setup().
void earlyBegin();
// Register the restart shutdown handler and close the DSP output gate.
void begin();
// Advance the startup sequence and poll FAULTZ. Call every main-loop pass.
void service();
// Orderly shutdown (blocking for a few ms). Safe to call repeatedly.
void shutdown();
// Serial command handler for lines starting with "amp".
void command(char *line);

State state();
const char *stateName();
bool faultLatched();

}  // namespace amp_control
