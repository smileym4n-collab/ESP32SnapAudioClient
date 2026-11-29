#include "loop_watch.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <rom/ets_sys.h>

#include <atomic>

namespace loop_watch {
namespace {
volatile const char *currentStage = "boot";
volatile uint32_t stageSinceMs = 0;
const char *reportedStage = nullptr;
uint32_t reportedSinceMs = 0, lastReportMs = 0;
esp_timer_handle_t checkTimer = nullptr, sampleTimer = nullptr;
std::atomic<uint32_t> timers[kTimers];
std::atomic<uint32_t> timerMax[kTimers];
std::atomic<uint32_t> i2sGapMax{0}, dmaHoldUs{0}, underruns{0};
void (*reportHook)() = nullptr;
void raiseMax(std::atomic<uint32_t> &slot, uint32_t value) {
  uint32_t previous = slot.load(std::memory_order_relaxed);
  while (value > previous &&
         !slot.compare_exchange_weak(previous, value, std::memory_order_relaxed)) {}
}
uint32_t timersSinceMs = 0;

// Core-1 profiler: a 1 kHz esp_timer (core 0) records which task core 1 is
// running. Each 2 s window is kept for reporting.
constexpr unsigned kSlots = 6, kWindow = 2000;
struct Slot { TaskHandle_t task; uint32_t count; };
Slot counting[kSlots] = {}, finished[kSlots] = {};
uint32_t samples = 0, other = 0, finishedOther = 0;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

void sample(void *) {
  TaskHandle_t task = xTaskGetCurrentTaskHandleForCPU(1);
  unsigned i = 0;
  while (i < kSlots && counting[i].task && counting[i].task != task) ++i;
  if (i == kSlots) ++other;
  else { counting[i].task = task; ++counting[i].count; }
  if (++samples == kWindow) {
    portENTER_CRITICAL(&lock);
    memcpy(finished, counting, sizeof(finished));
    finishedOther = other;
    portEXIT_CRITICAL(&lock);
    memset(counting, 0, sizeof(counting));
    samples = other = 0;
  }
}

void formatShares(char *out, size_t size) {
  Slot copy[kSlots];
  uint32_t rest;
  portENTER_CRITICAL(&lock);
  memcpy(copy, finished, sizeof(copy));
  rest = finishedOther;
  portEXIT_CRITICAL(&lock);
  size_t used = 0;
  out[0] = '\0';
  for (const auto &slot : copy) {
    if (!slot.task || !slot.count) continue;
    used += snprintf(out + used, used < size ? size - used : 0, " %s=%u%%",
                     pcTaskGetName(slot.task), unsigned(slot.count * 100 / kWindow));
  }
  if (rest) snprintf(out + used, used < size ? size - used : 0, " other=%u%%", unsigned(rest * 100 / kWindow));
}

void check(void *) {
  const uint32_t now = millis(), since = stageSinceMs;
  const char *name = const_cast<const char *>(currentStage);
  const uint32_t stalled = now - since;
  if (stalled < 2000) return;
  const bool fresh = name != reportedStage || since != reportedSinceMs;
  if (fresh || now - lastReportMs >= 10000) {
    char shares[160];
    formatShares(shares, sizeof(shares));
    ets_printf("[loop] stalled %u ms in %s (free internal=%u) core1:%s\n", unsigned(stalled), name,
               unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)), shares);
    reportedStage = name;
    reportedSinceMs = since;
    lastReportMs = now;
  }
}
}  // namespace

void begin() {
  stageSinceMs = millis();
  esp_timer_create_args_t args = {};
  args.callback = check;
  args.name = "loop_watch";
  if (esp_timer_create(&args, &checkTimer) == ESP_OK) esp_timer_start_periodic(checkTimer, 500000);
  args.callback = sample;
  args.name = "core1_profile";
  if (esp_timer_create(&args, &sampleTimer) == ESP_OK) esp_timer_start_periodic(sampleTimer, 1000);
}

void stage(const char *name) {
  currentStage = name;
  stageSinceMs = millis();
}

uint32_t stalledMs() { return millis() - stageSinceMs; }

void addTime(Timer timer, uint32_t us) {
  timers[timer].fetch_add(us, std::memory_order_relaxed);
  raiseMax(timerMax[timer], us);
}
void noteI2sGap(uint32_t us) {
  raiseMax(i2sGapMax, us);
  const uint32_t hold = dmaHoldUs.load(std::memory_order_relaxed);
  if (hold && us > hold) underruns.fetch_add(1, std::memory_order_relaxed);
}
void setReportHook(void (*hook)()) { reportHook = hook; }
void setDmaHoldUs(uint32_t us) { dmaHoldUs.store(us, std::memory_order_relaxed); }

void report() {
  char shares[160];
  formatShares(shares, sizeof(shares));
  Serial.printf("[loop] core 1 over the last 2 s:%s\n", shares);
  const uint32_t now = millis(), elapsedUs = (now - timersSinceMs) * 1000;
  timersSinceMs = now;
  uint32_t t[kTimers], longest[kTimers];
  for (unsigned i = 0; i < kTimers; ++i) {
    t[i] = timers[i].exchange(0, std::memory_order_relaxed);
    longest[i] = timerMax[i].exchange(0, std::memory_order_relaxed);
  }
  const uint32_t gap = i2sGapMax.exchange(0, std::memory_order_relaxed), hold = dmaHoldUs.load();
  const uint32_t dry = underruns.exchange(0, std::memory_order_relaxed);
  if (gap) {
    Serial.printf("[loop] longest gap between I2S writes %.1f ms (DMA buffers hold %.1f ms); "
                  "%lu underruns; longest audioWrite %.1f ms\n", gap / 1000.0f, hold / 1000.0f,
                  static_cast<unsigned long>(dry), longest[kAudioWrite] / 1000.0f);
  }
  if (reportHook) reportHook();
  if (!elapsedUs || !t[kAudioWrite]) return;
  // audioWrite = decode + volume + resampler + output; output = probe + DSP +
  // gain + I2S; I2S includes time blocked waiting for free DMA buffers.
  const float all = 100.0f*t[kAudioWrite]/elapsedUs, out = 100.0f*t[kOutputWrite]/elapsedUs,
      i2s = 100.0f*t[kI2sWrite]/elapsedUs;
  Serial.printf("[loop] output chain: total %.1f%% = decode+volume+resample %.1f%% + output %.1f%% "
                "(of which I2S write incl. waiting %.1f%%)\n", all, all - out, out, i2s);
}
}  // namespace loop_watch
