#pragma once

#include <stdint.h>

// Main-loop stall reporter. The loop records which step it is in; a 500 ms
// esp_timer callback prints "[loop] stalled N ms in <step>" once the loop has
// not moved for 2 s, and again every 10 s while it stays stuck. It never resets
// the board. Printing uses ets_printf (ROM, no locks), so a loop stuck while
// holding the Serial lock cannot block the timer task. A 1 kHz sampler also
// records which task core 1 is running, so a stall report shows the culprit.
namespace loop_watch {
void begin();
void stage(const char *name);
// Milliseconds since the main loop last moved to a new step.
uint32_t stalledMs();
// Output-chain timers (microseconds, accumulated from the audio task).
enum Timer : unsigned { kAudioWrite, kOutputWrite, kI2sWrite, kTimers };
void addTime(Timer timer, uint32_t us);
// Longest gap between I2S writes (time the DMA buffers must cover alone).
void noteI2sGap(uint32_t us);
// Set once at I2S start: how long the DMA buffers hold, for the report.
void setDmaHoldUs(uint32_t us);
// Extra lines for 'dsp load' (Snapclient queue state), registered by the mode.
void setReportHook(void (*hook)());
// Prints the share of core 1 each task used in the last 2 s window and the
// output-chain timers as a share of real time since the previous report.
void report();
}  // namespace loop_watch
