#pragma once

/*
  ESP32 audio client configuration.
  Version: 2.4.0
  Edit values below for your local network, Snapserver, and Bluetooth naming.
*/

#include <Arduino.h>

#include "power_source.h"

#ifndef APP_FIRMWARE_VERSION
#define APP_FIRMWARE_VERSION "2.4.0"
#endif

#ifndef APP_FIRMWARE_VERSION_TAG
#define APP_FIRMWARE_VERSION_TAG "v2.4.0"
#endif

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy include/secrets.example.h to include/secrets.h and set Wi-Fi credentials."
#define SNAP_WIFI_SSID_SECRET ""
#define SNAP_WIFI_PASSWORD_SECRET ""
#endif

namespace app_config {

enum class OperatingMode : uint8_t { Snapclient, Bluetooth };

inline const char *operatingModeName(OperatingMode mode) {
  switch (mode) {
    case OperatingMode::Snapclient:
      return "Snapclient";
    case OperatingMode::Bluetooth:
      return "Bluetooth";
    default:
      return "Unknown";
  }
}

static constexpr char PROJECT_TITLE[] = "ESP32 Audio Client";
static constexpr char FIRMWARE_VERSION[] = APP_FIRMWARE_VERSION;
static constexpr char FIRMWARE_VERSION_TAG[] = APP_FIRMWARE_VERSION_TAG;
static constexpr char TARGET_MODULE[] = "ESP32-WROVER-IE-N16R8";

// ---------- Wi-Fi ----------
static constexpr char SNAP_WIFI_SSID[] = SNAP_WIFI_SSID_SECRET;
static constexpr char SNAP_WIFI_PASSWORD[] = SNAP_WIFI_PASSWORD_SECRET;
static constexpr uint32_t SNAP_WIFI_CONNECT_TIMEOUT_MS = 20000;
static constexpr uint32_t SNAP_WIFI_RETRY_DELAY_MS = 500;
static constexpr uint32_t SNAP_WIFI_MONITOR_INTERVAL_MS = 1000;
static constexpr uint32_t SNAP_WIFI_STARTUP_RETRY_INTERVAL_MS = 5000;
// Minimum time between fresh WiFi.begin() calls after a refused attempt.
static constexpr uint32_t SNAP_WIFI_REBEGIN_MIN_MS = 3000;
// Consecutive 1 s Wi-Fi monitor checks that must fail before Snapclient mode
// falls back to a full restart. Lets a brief link blip recover (the stack
// auto-reconnects) instead of rebooting and dropping ~seconds of playback.
static constexpr uint8_t SNAP_WIFI_LOSS_GRACE_CHECKS = 5;

// ---------- Local control API ----------
// Used by companion apps for ESP32-specific controls that Snapserver does not
// expose, such as local channel routing.
static constexpr uint16_t CONTROL_API_PORT = 8080;
static constexpr bool OTA_FIRMWARE_UPDATE_ENABLED = true;
static constexpr size_t OTA_PARTITION_HEADROOM_BYTES = 4096;
static constexpr uint32_t OTA_REBOOT_DELAY_MS = 500;
// When an OTA upload starts, fade the Snapclient audio to silence over this
// window and then stop the decode/network tasks, so the flash and HTTP upload
// are not fighting Opus decode and the Snapcast stream for CPU and Wi-Fi.
static constexpr uint32_t OTA_AUDIO_FADE_MS = 100;
// Wait this long after starting the fade before stopping playback, so the ramp
// reaches the DAC and the I2S DMA (~128 ms deep) drains cleanly first.
static constexpr uint32_t OTA_AUDIO_QUIESCE_DELAY_MS = 220;

// ---------- INA236 battery monitor ----------
// The address is detected across all INA236A/INA236B A0 combinations.
// ADCRANGE=0 gives a +/-81.92 mV shunt range; with the 20 mOhm shunt this
// covers approximately +/-4.096 A at 125 uA/LSB.
static constexpr uint32_t BATTERY_I2C_FREQUENCY_HZ = 400000;
static constexpr float BATTERY_SHUNT_RESISTANCE_OHMS = 0.020f;
static constexpr float BATTERY_CURRENT_LSB_AMPS = 0.000125f;
static constexpr uint32_t BATTERY_POLL_INTERVAL_MS = 5000;
static constexpr float BATTERY_PERCENT_SMOOTH_ALPHA = 0.20f;
static constexpr PowerSource DEFAULT_POWER_SOURCE = PowerSource::Battery;
static constexpr int BATTERY_LOW_WARNING_PERCENT = 20;

// ---------- Snapserver ----------
inline IPAddress snapServerIp() { return IPAddress(192, 168, 5, 106); }
static constexpr uint16_t SNAP_SERVER_PORT = 1704;
static constexpr char SNAP_HOST_NAME[] = "esp32-wrover-snapclient-v6";
static constexpr char SNAP_CLIENT_NAME[] = "esp32-wrover-snapclient-v6";

// ---------- Bluetooth ----------
static constexpr char BLUETOOTH_DEVICE_NAME[] = "CoolCube";
static constexpr size_t BLUETOOTH_DEVICE_NAME_MAX_LENGTH = 31;
static constexpr bool BLUETOOTH_AUTO_RECONNECT = false;
static constexpr uint32_t BLUETOOTH_IDLE_DELAY_MS = 25;
static constexpr uint32_t BLUETOOTH_DEFAULT_SAMPLE_RATE = 44100;

// ---------- Runtime mode switching ----------
// Cold boot defaults to Snapclient.
// A running-system button press toggles to the other mode and restarts.
static constexpr uint32_t MODE_SWITCH_DEBOUNCE_MS = 40;
static constexpr uint32_t MODE_SWITCH_RESTART_DELAY_MS = 100;
static constexpr uint32_t MODE_SWITCH_MAGIC = 0x534D4F44;  // "SMOD"

// ---------- Status LED behavior ----------
// Snapclient blinks while connecting to Wi-Fi and is steady once connected.
// Bluetooth blinks while waiting for a source and is steady once connected.
static constexpr uint32_t MODE_LED_WIFI_BLINK_INTERVAL_MS = 250;
static constexpr uint32_t MODE_LED_BLUETOOTH_BLINK_INTERVAL_MS = 250;
static constexpr uint32_t MODE_LED_LOW_BATTERY_CYCLE_MS = 1000;

// ---------- Audio format ----------
// Opus transport is decoded to 48 kHz PCM on the ESP32 output path.
static constexpr uint32_t AUDIO_SAMPLE_RATE = 48000;
static constexpr uint8_t AUDIO_BITS_PER_SAMPLE = 16;
static constexpr uint8_t AUDIO_CHANNELS = 2;

// ---------- I2S / DMA tuning ----------
// 8 x 1024 bytes = 43 ms at 48 kHz (46 ms at 44.1 kHz). Everything after the
// DMA buffers (volume pot, DSP changes) is heard this much later, so 24 buffers
// (128 ms) made the pot feel slow. The Snapclient queue upstream absorbs network jitter; these
// only need to cover output-task scheduling, which has headroom since the
// PSRAM workaround flags were removed.
static constexpr uint8_t I2S_DMA_BUFFER_COUNT = 8;
// Classic ESP32 I2S driver requires the DMA buffer size to stay within 8..1024.
static constexpr uint16_t I2S_DMA_BUFFER_SIZE = 1024;
// Bluetooth starts after the BT stack has allocated its task/heap, so keep its
// I2S DMA footprint smaller than the Snapclient Wi-Fi path.
static constexpr uint8_t BLUETOOTH_I2S_DMA_BUFFER_COUNT = 8;
static constexpr uint16_t BLUETOOTH_I2S_DMA_BUFFER_SIZE = 512;
static constexpr bool I2S_USE_AUDIO_PLL = true;
static constexpr uint32_t AUDIO_UNMUTE_RAMP_MS = 35;
static constexpr uint32_t AUDIO_MODE_CHANGE_MUTE_RAMP_MS = 35;

// ---------- Buffering / stability ----------
// Compressed Snapcast queue in PSRAM. 512 KB holds several seconds of FLAC
// (~110 KB/s) or far more Opus (~24 KB/s).
static constexpr uint32_t SNAP_OUTPUT_QUEUE_BYTES = 524288;
// Start and refill thresholds are amounts of queued audio, measured by chunk
// count times the chunk length (estimated from the arrival rate). Byte
// thresholds tuned for Opus gave FLAC only a 0.24 s cushion, and FLAC's byte
// rate falls to almost nothing in quiet passages, so bytes cannot measure time.
// Start output once this much audio is queued. This is the cushion against
// upstream stalls (Spotify/librespot/Snapserver/Wi-Fi): with 1.1 s, a ~0.5 s
// late delivery still triggered a refill. It adds start-up latency only; the
// pot and DSP act after the queue.
static constexpr uint32_t SNAP_OUTPUT_ACTIVATION_MS = 2000;
// In steady state the queue holds about the start cushion (the server streams
// ~real-time), so refill must only fire on a genuine near-empty. Trip it low
// and resume just above steady state, so a refill is a short blip.
static constexpr uint32_t SNAP_OUTPUT_REBUFFER_START_MS = 250;
static constexpr uint32_t SNAP_OUTPUT_REBUFFER_RESUME_MS = 1500;
// Prefer a short refill pause over playing through an underrun as distortion.
static constexpr bool SNAPCLIENT_REBUFFER_ENABLED = true;
// Snapclient volume factor after the decoder. Was 0.85 (-1.4 dB) to keep hot
// material from crunching, but it sits after the decoder so it cannot prevent
// decoder clipping, and the DSP limiter now catches overs before the DAC.
static constexpr float SNAPCLIENT_OUTPUT_GAIN = 1.00f;
// Final safety trim applied to the actual Snapclient PCM samples immediately
// before they are handed to I2S. This does not affect Bluetooth mode.
static constexpr float SNAPCLIENT_FINAL_PCM_GAIN = 1.00f;
// Debounce persisted control writes for channel routing, power source, and
// Bluetooth naming so chatty companion apps do not flash-write while playback
// is trying to keep the Snapserver stream fed.
static constexpr uint32_t SNAPCLIENT_CONTROL_SAVE_DEBOUNCE_MS = 1500;
// Snapclient resampler for clock-drift correction. Under evaluation: with it,
// Opus decode + volume + resampler measured ~78% of core 1 at 48 kHz, leaving
// no headroom (glitches, starved main loop). Off: the queue is kept centred by
// the rebuffer/overflow logic instead, and multi-room sync can drift.
static constexpr bool SNAPCLIENT_USE_RESAMPLER = false;
static constexpr float SNAPCLIENT_MIN_PLAYBACK_FACTOR = 0.9990f;
static constexpr float SNAPCLIENT_MAX_PLAYBACK_FACTOR = 1.0010f;
static constexpr float SNAPCLIENT_UNITY_DEADBAND = 0.0002f;
// Keep the upstream processing-lag baseline so Snapcast startup timing still
// lands close to the server buffer target without changing Bluetooth logic.
static constexpr int SNAPCLIENT_PROCESSING_LAG_MS = -172;
// Adjust gently rather than chasing every update.
static constexpr int SNAPCLIENT_SYNC_INTERVAL = 25;
// malloc() requests of at least this size go to PSRAM first. The SDK default
// (4096) sent every smaller allocation (Snapclient chunks, strings, HTTP
// buffers) to internal RAM, which ran down to 16 bytes free while streaming and
// starved Wi-Fi (the stream stops arriving). At 256 about 28 KB stays free, and
// core-1 load measured the same as at 4096. The Wi-Fi driver, DMA buffers and
// task stacks request internal RAM explicitly, so they are unaffected.
static constexpr uint32_t PSRAM_ALLOC_THRESHOLD_BYTES = 256;
// ---------- Runtime ----------
static constexpr uint32_t CPU_FREQ_MHZ = 240;
static constexpr uint32_t SERIAL_BAUD = 115200;
static constexpr uint32_t MAIN_LOOP_DELAY_MS = 1;
static constexpr bool SNAP_USE_FAST_LOOP = true;
// The Opus decode/output task is pinned to core 1 by the Snapclient library, so
// run the network receive loop on core 0 (alongside the Wi-Fi/LwIP stack). That
// dedicates core 1 to Opus decode + I2S and stops packet receive from preempting
// decode - the cause of the periodic short play/pause stutter on the shared core.
// Revert to 1 if bench testing shows core 0 starving the receive loop.
static constexpr BaseType_t SNAPCLIENT_TASK_CORE = 0;
static constexpr UBaseType_t SNAPCLIENT_TASK_PRIORITY = 5;
static constexpr uint32_t SNAPCLIENT_TASK_STACK_WORDS = 8192;
static constexpr uint32_t SNAPCLIENT_TASK_DELAY_MS = 0;
static constexpr uint32_t SNAPCLIENT_TASK_STOP_TIMEOUT_MS = 1000;
// If output writes stop while encoded audio is still buffered or recently
// arriving, restart to recover the stuck playback path. Requiring active stream
// data avoids rebooting simply because playback is paused.
static constexpr uint32_t SNAPCLIENT_OUTPUT_STALL_TIMEOUT_MS = 10000;
static constexpr uint32_t SNAPCLIENT_INPUT_RECENT_TIMEOUT_MS = 15000;
// Leave periodic Snapclient stats off during live audio testing so the UART
// does not add avoidable scheduling pressure. Warnings/errors still log.
static constexpr bool SNAPCLIENT_PERIODIC_STATS_ENABLED = false;
// Keep hot-path PCM peak scans and one-second I2S stats disabled unless needed
// during bench diagnosis.
static constexpr bool AUDIO_DEBUG_STATS_ENABLED = false;
static constexpr uint32_t RESTART_DELAY_MS = 1500;
static constexpr uint32_t AUDIO_DEBUG_LOG_INTERVAL_MS = 1000;

}  // namespace app_config
