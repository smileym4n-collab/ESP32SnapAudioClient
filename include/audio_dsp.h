#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

#if defined(__GNUC__)
#define DSP_INLINE inline __attribute__((always_inline))
#else
#define DSP_INLINE inline
#endif

// Shared speaker DSP engine. This file and src/audio_dsp.cpp are kept identical
// in ESP32BTAudioClient and ESP32SnapAudioClient.
namespace audio_dsp {
constexpr unsigned kSchema = 3;
constexpr unsigned kPeqSlots = 8;
constexpr unsigned kPresets = 2;
constexpr unsigned kMaxFilters = kPeqSlots + 4;  // high-pass (2) + low-pass (2) + PEQ
constexpr unsigned kMaxRate = 96000;
constexpr unsigned kDelaySamples = 961;  // 10 ms at maximum supported rate
constexpr unsigned kLimiterLookahead = 32;  // samples: 0.73 ms at 44.1 kHz, 0.67 ms at 48 kHz

// Parametric EQ section types (RBJ cookbook).
enum class FilterType : uint8_t { Peak, LowShelf, HighShelf, Notch };
// High-pass / low-pass alignments. LR2 = one Q 0.5 biquad, BW2 = one Q 0.7071
// biquad, LR4 = two Q 0.7071 biquads, BW4 = Q 0.5412 + Q 1.3066 biquads.
enum class PassType : uint8_t { Off, LR2, BW2, LR4, BW4 };

struct Peq {
  float frequency = 1000, q = 0.70710678f, gainDb = 0;
  uint8_t enabled = 0;
  FilterType type = FilterType::Peak;
  uint8_t reserved[2] = {};
};
struct OutputConfig {
  float gainDb = 0, delayMs = 0;
  float highpassHz = 1000, lowpassHz = 1000;
  PassType highpass = PassType::Off, lowpass = PassType::Off;
  uint8_t inverted = 0, muted = 0;
  Peq peq[kPeqSlots];
};
// Loudness compensation, applied to the mono signal before the crossover. The
// boost follows the master level (volume pot or shell master): it is zero at or
// above referenceDb and grows by `slope` dB per dB below it, up to bassDb.
// The treble shelf scales in proportion and reaches trebleDb at full boost.
// First-order shelves added in parallel, so the boost moves smoothly.
struct Loudness {
  float referenceDb = -20, slope = 0.25f;
  float bassDb = 6, bassHz = 100;
  float trebleDb = 0, trebleHz = 8000;
  uint8_t enabled = 0;
  uint8_t reserved[3] = {};
};
// Psychoacoustic bass: content below cutoffHz is normalised by its envelope and
// passed through Chebyshev polynomials, giving exact 2nd/3rd harmonics in
// proportion to the bass level. The harmonics (cutoffHz..4*cutoffHz) are mixed
// back at levelDb. blend 0 = all 2nd harmonic (warmer), 1 = all 3rd (tighter).
struct VirtualBass {
  float cutoffHz = 80, levelDb = -6, blend = 0.5f;
  uint8_t enabled = 0;
  uint8_t reserved[3] = {};
};
// Look-ahead peak limiter on both driver outputs with one shared gain, so the
// driver balance is preserved. Adds kLimiterLookahead samples of latency when on.
struct Limiter {
  float thresholdDb = 0, releaseMs = 150;
  uint8_t enabled = 1;
  uint8_t reserved[3] = {};
};
// One complete speaker tuning (a preset).
struct Config {
  uint8_t highRight = 0;
  uint8_t reserved[3] = {};
  OutputConfig output[2];  // HIGH (tweeter), LOW (woofer); never transport L/R
  Loudness loudness;
  VirtualBass bass;
  Limiter limiter;
};
// What is persisted: both presets, which one is active, and the shell master.
struct Store {
  uint32_t schema = kSchema;
  float masterDb = 0;
  uint8_t active = 0;
  uint8_t reserved[3] = {};
  Config presets[kPresets];
};

// Preset 0 "rew": REW-measured 3500 Hz LR4 crossover, 75 Hz BW4 woofer
// subsonic, 0.04167 ms tweeter delay. Preset 1 "original": 2400 Hz LR4 only.
// Both start with loudness and virtual bass off and the limiter on at 0 dBFS.
extern const char *const kPresetNames[kPresets];
Config presetDefaults(unsigned preset);
Store storeDefaults();

// Restores a saved blob. Accepts the current schema and migrates schema 1
// (232 bytes: one config, 6 PEQ; becomes the active "original" preset) and
// schema 2 (612 bytes: presets without the enhancement stages). Returns
// Invalid (and leaves out unchanged) otherwise.
enum class LoadResult { Invalid, Loaded, Migrated };
LoadResult loadStore(const void *blob, size_t length, unsigned rate, Store &out);

struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};
struct Prepared {
  Biquad filters[2][kMaxFilters];
  unsigned filterCount[2] = {0, 0};
  float gains[2] = {1, 1};
  unsigned delays[2] = {};
  unsigned rate = 0;
  // Automatic headroom: common input attenuation so that neither output's
  // steady-state response (filters, PEQ and trim) exceeds unity gain.
  float headroom = 1;
  float toneStep = 0, toneGain = 0;
  bool highRight = false;
  // Loudness: one-pole shelf coefficients and the level-to-boost mapping.
  bool loudness = false;
  float loudRefDb = 0, loudSlope = 0, loudBassDb = 0, loudTrebleDb = 0;
  float loudBassA = 0, loudTrebleA = 0, loudSmooth = 0;
  // Virtual bass: band extraction (HP cutoff/4, LP cutoff), harmonic band
  // (HP cutoff, LP 4*cutoff), envelope smoothing and mix.
  bool bass = false;
  Biquad bassIn[2], bassOut[2];
  float bassGain = 0, bassH2 = 0, bassH3 = 0, bassPowerA = 0;
  // Limiter: linear threshold, attack and release coefficients.
  bool limiter = false;
  float limitThreshold = 1, limitAttack = 0, limitRelease = 0;
};

bool validate(const Config &config, unsigned rate, const char *&error);
bool validate(const Store &store, unsigned rate, const char *&error);
bool prepare(const Config &config, unsigned rate, float toneHz, float toneDb,
             Prepared &out, const char *&error);
float dbGain(float db);
// Peak steady-state magnitude of one prepared output, including its gain.
float peakGain(const Prepared &prepared, unsigned output, const Config &config);
// Loudness boost in dB (bass, treble) for a master level in dB.
void loudnessBoost(const Prepared &prepared, float masterDb, float &bassDb, float &trebleDb);

// Large sample storage is allocated once (in PSRAM where available) before audio
// starts. Keep the active coefficients, filter states and atomics in internal
// RAM. The mailbox (the next prepared bank) is only copied when settings change,
// so it lives here too and costs no internal RAM on boards with PSRAM.
struct Workspace {
  float delay[2][kDelaySamples] = {};
  float sine[1025] = {};
  Prepared mailbox;
};

// Single producer (main loop) / single consumer (existing audio writer).
// Mailbox ownership is transferred with acquire/release; the writer never waits.
class Engine {
 public:
  bool begin(Workspace *workspace);  // before starting either source task
  bool publish(const Prepared &prepared);
  bool pending() const { return pending_.load(std::memory_order_acquire); }
  void setMaster(float gain) { masterTarget_.store(gain, std::memory_order_relaxed); }
  void setAllowed(bool value) { allowed_.store(value, std::memory_order_release); }
  void process(const int16_t *stereo, int16_t *output, size_t frames, unsigned rate);
  uint32_t clipped() const { return clips_.load(std::memory_order_relaxed); }
  unsigned appliedRate() const { return appliedRate_.load(std::memory_order_relaxed); }
  // Lowest limiter gain since the previous call (1 = no limiting), then reset.
  float takeLimiterMinGain() { return limiterMin_.exchange(1, std::memory_order_relaxed); }
  // Largest output sample since the previous call (1 = digital full scale,
  // before clipping, so >1 means overs), then reset.
  float takeOutputPeak() { return outputPeak_.exchange(0, std::memory_order_relaxed); }
  // Current loudness boost in dB (bass) as applied by the audio writer.
  float loudnessBassDb() const { return loudBassDb_.load(std::memory_order_relaxed); }
 private:
  struct State { float z1 = 0, z2 = 0; };
  Prepared active_;
  std::atomic<bool> pending_{false}, allowed_{false};
  std::atomic<float> masterTarget_{1}, limiterMin_{1}, loudBassDb_{0}, outputPeak_{0};
  std::atomic<uint32_t> clips_{0}, appliedRate_{0};
  State state_[2][kMaxFilters];
  State bassState_[4];
  Workspace *workspace_ = nullptr;
  unsigned position_ = 0;
  float envelope_ = 0, master_ = 0, phase_ = 0;
  float loudLow_ = 0, loudHigh_ = 0, loudBassK_ = 0, loudTrebleK_ = 0;
  bool loudSettle_ = true;
  float bassPower_ = 0;
  float limitDelay_[2][kLimiterLookahead] = {};
  // Sliding maximum of the per-sample peaks over the look-ahead window, kept
  // as a monotonic queue (about two comparisons per sample instead of a scan).
  // Times are 8-bit sample counts; entries expire after kLimiterLookahead.
  static constexpr unsigned kLimitQueue = 64;  // power of two > window
  float limitQueuePeak_[kLimitQueue] = {};
  uint8_t limitQueueTime_[kLimitQueue] = {};
  unsigned limitHead_ = 0, limitTail_ = 0;
  uint8_t limitClock_ = 0;
  unsigned limitPosition_ = 0;
  float limitGain_ = 1, limitHeldPeak_ = -1, limitRequired_ = 1;
  void reset();
  // Defined here and forced inline: an out-of-line call per biquad per sample
  // is a measurable share of the ESP32 audio budget.
  DSP_INLINE float filter(float x, const Biquad &c, State &s) {
    const float y = c.b0*x + s.z1;
    s.z1 = c.b1*x - c.a1*y + s.z2;
    s.z2 = c.b2*x - c.a2*y;
    return y;
  }
  float virtualBass(float x);
};
}  // namespace audio_dsp
