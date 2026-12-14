#include "dsp_control.h"

#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#ifdef ESP32
#include <esp_heap_caps.h>
#include "loop_watch.h"
#endif
#include "board_config.h"
#ifdef ESP32
#include "soft_i2c.h"
#endif

namespace dsp_control {
namespace {
// Where DSP messages go: Serial, or Serial plus a web reply while
// command(line, copy) runs. Everything here runs in the main loop task.
Print *con = &Serial;
using namespace audio_dsp;
constexpr char kPrefsNamespace[] = "speaker-dsp";
constexpr char kPrefsKey[] = "config";
Engine engine;
Workspace *workspace = nullptr;
bool workspaceOkay = false;
Store store;
Config &config() { return store.presets[store.active]; }
float appliedHeadroom = 1;
std::atomic<unsigned> requestedRate{48000}, route{0};
std::atomic<bool> validFormat{true}, started{false};
std::atomic<uint32_t> maxBlockUs{0}, busyUs{0}, busyFrames{0};
unsigned compiledRate = 0;
bool bluetooth = false, dirty = true, dacConfigured = false, dacOkay = true, dacMuted = true;
bool preparedValid = false;
bool stopped = false, potEnabled = false, unsaved = false;
// Output gate owned by the amplifier sequencer: closed until the TPA3126 is
// enabled and unmuted, so the engine's 20 ms master ramp is the volume ramp.
bool outputGateOpen = true, outputReadyState = false;
float toneHz = 0, toneDb = -30, potFiltered = 0, masterDb = 0;
int adcRaw = -1;
uint32_t lastPotMs = 0;
int potHistory[3] = {-1, -1, -1};  // last raw readings, for a median-of-3
// Main-loop timing: the pot, DSP settings and the amplifier are all serviced from
// the loop, so a slow loop shows up as laggy volume. Reported by 'dsp load'.
uint32_t serviceCalls = 0, serviceMaxGapMs = 0, serviceLastMs = 0, serviceReportMs = 0;
uint32_t lastPotReportMs = 0;
int lastPotReportRaw = -1;
bool potLogEnabled = true;
const char *configState = "defaults";
const char *types[] = {"peak", "lowshelf", "highshelf", "notch"};
const char *passTypes[] = {"off", "lr2", "bw2", "lr4", "bw4"};

int lastI2cError = 0;
int lastI2cRegister = -1;
bool dacWrite(uint8_t reg, uint8_t value) {
#ifdef ESP32
  int error = 0;
  for (int attempt = 0; attempt < 3; ++attempt) {
    error = soft_i2c::writeRegister(board_config::PCM5122_I2C_ADDRESS, reg, value);
    if (error == 0) return true;
    soft_i2c::recoverBus();
  }
#else
  Wire1.beginTransmission(board_config::PCM5122_I2C_ADDRESS);
  Wire1.write(reg);
  Wire1.write(value);
  const int error = Wire1.endTransmission();
  if (error == 0) return true;
#endif
  lastI2cError = error;
  lastI2cRegister = reg;
  return false;
}
bool dacRead(uint8_t reg, uint8_t &value) {
#ifdef ESP32
  for (int attempt = 0; attempt < 3; ++attempt) {
    const int error = soft_i2c::readRegister(board_config::PCM5122_I2C_ADDRESS, reg, value);
    if (error == 0) return true;
    lastI2cError = error;
    lastI2cRegister = reg;
    soft_i2c::recoverBus();
  }
  return false;
#else
  Wire1.beginTransmission(board_config::PCM5122_I2C_ADDRESS);
  Wire1.write(reg);
  if (Wire1.endTransmission(false) != 0 ||
      Wire1.requestFrom(board_config::PCM5122_I2C_ADDRESS,
                        static_cast<uint8_t>(1)) != 1) {
    return false;
  }
  value = static_cast<uint8_t>(Wire1.read());
  return true;
#endif
}
const char *dacPowerStateName(uint8_t state) {
  switch (state & 0x0F) {
    case 0x0: return "powerdown";
    case 0x1: return "wait-charge-pump";
    case 0x2:
    case 0x3: return "calibration";
    case 0x4: return "volume-ramp-up";
    case 0x5: return "run";
    case 0x6: return "output-short";
    case 0x7: return "volume-ramp-down";
    case 0x8: return "standby";
    default: return "unknown";
  }
}
void dacStatus() {
  if (!dacConfigured) {
    con->println("[dsp-dac] I2C disabled");
    return;
  }

  uint8_t powerRequest = 0, pll = 0, pllReference = 0, dacClock = 0;
  uint8_t pllP = 0, pllJ = 0, pllDMsb = 0, pllDLsb = 0, pllR = 0;
  uint8_t dspDivider = 0, dacDivider = 0, cpDivider = 0, osrDivider = 0;
  uint8_t idacMsb = 0, idacLsb = 0, clockFlex = 0;
  uint8_t mute = 0, format = 0, volumeLeft = 0, volumeRight = 0;
  uint8_t rate = 0, bckRatioHigh = 0, bckRatioLow = 0;
  uint8_t clock = 0, clockFault = 0, analogMute = 0, shortStatus = 0;
  uint8_t xsmute = 0, power = 0;
  const bool readOkay = dacWrite(0, 0) &&
      dacRead(2, powerRequest) && dacRead(4, pll) &&
      dacRead(13, pllReference) && dacRead(14, dacClock) &&
      dacRead(20, pllP) && dacRead(21, pllJ) &&
      dacRead(22, pllDMsb) && dacRead(23, pllDLsb) && dacRead(24, pllR) &&
      dacRead(27, dspDivider) && dacRead(28, dacDivider) &&
      dacRead(29, cpDivider) && dacRead(30, osrDivider) &&
      dacRead(35, idacMsb) && dacRead(36, idacLsb) &&
      dacRead(37, clockFlex) && dacRead(3, mute) && dacRead(40, format) &&
      dacRead(61, volumeLeft) && dacRead(62, volumeRight) &&
      dacRead(91, rate) && dacRead(92, bckRatioHigh) &&
      dacRead(93, bckRatioLow) && dacRead(94, clock) &&
      dacRead(95, clockFault) && dacRead(108, analogMute) &&
      dacRead(109, shortStatus) && dacRead(114, xsmute) &&
      dacRead(118, power);
  if (!readOkay) {
    con->printf("[dsp-dac] readback=FAILED address=0x%02X SDA=%d SCL=%d\n",
                  board_config::PCM5122_I2C_ADDRESS,
                  board_config::PCM5122_I2C_SDA_PIN,
                  board_config::PCM5122_I2C_SCL_PIN);
    return;
  }

  const unsigned bckRatio =
      (static_cast<unsigned>(bckRatioHigh & 0x01) << 8) | bckRatioLow;
  con->printf(
      "[dsp-dac] readback=OK addr=0x%02X mute=0x%02X format=0x%02X volumeL=0x%02X volumeR=0x%02X\n",
      board_config::PCM5122_I2C_ADDRESS, mute, format, volumeLeft, volumeRight);
  con->printf(
      "[dsp-dac] clockConfig powerReq=0x%02X pll=0x%02X ref=0x%02X dacSrc=0x%02X P=%u J=%u D=%u R=%u DDSP=%u DDAC=%u DNCP=%u DOSR=%u IDAC=%u flex=0x%02X\n",
      powerRequest, pll, pllReference, dacClock,
      static_cast<unsigned>((pllP & 0x0F) + 1),
      static_cast<unsigned>(pllJ & 0x3F),
      static_cast<unsigned>((static_cast<unsigned>(pllDMsb & 0x3F) << 8) | pllDLsb),
      static_cast<unsigned>((pllR & 0x0F) + 1),
      static_cast<unsigned>((dspDivider & 0x7F) + 1),
      static_cast<unsigned>((dacDivider & 0x7F) + 1),
      static_cast<unsigned>((cpDivider & 0x7F) + 1),
      static_cast<unsigned>((osrDivider & 0x7F) + 1),
      static_cast<unsigned>((static_cast<unsigned>(idacMsb) << 8) | idacLsb),
      clockFlex);
  con->printf(
      "[dsp-dac] fsCode=%u sckRatioCode=%u bckRatio=%u clock=0x%02X clockFault=0x%02X analogMute=0x%02X short=0x%02X xsmute=0x%02X boot=%s power=0x%X(%s)\n",
      static_cast<unsigned>((rate >> 4) & 0x07),
      static_cast<unsigned>(rate & 0x0F), bckRatio, clock, clockFault,
      analogMute, shortStatus, xsmute,
      (power & 0x80) != 0 ? "done" : "busy",
      static_cast<unsigned>(power & 0x0F), dacPowerStateName(power));
}
void masterUpdate() {
  if (!potEnabled) masterDb = store.masterDb;
  engine.setMaster((!outputGateOpen || masterDb <= -80) ? 0 : dbGain(masterDb));
}
const char *i2cErrorName(int error) {
  switch (error) {
    case 0: return "ok";
    case 1: return "data too long";
    case 2: return "address NACK - nothing answered";
    case 3: return "data NACK";
    case 4: return "bus error";
    case 5: return "timeout - SCL/SDA held low?";
    default: return "unknown";
  }
}
bool dacProgram() {
  // TI PCM5122 SLAS763C section 8.3.6.3 requires software-mode 3-wire I2S
  // to program the PLL and all clock dividers. BCK is 32*fS for our 16-bit
  // stereo frames. Table 131's 44.1/48-kHz, ratio-32 settings share these
  // values: BCK * 32 * 2 = 2048*fS, DSP=1024*fS, DAC=128*fS,
  // OSR=16*fS and charge-pump clock=32*fS.
  return
      dacWrite(0, 0) &&
      dacWrite(3, 0x11) &&       // soft mute L/R while clock tree changes
      dacWrite(2, 0x10) &&       // request standby
      dacWrite(4, 0x01) &&       // PLL enabled
      dacWrite(13, 0x10) &&      // PLL reference = BCK
      dacWrite(14, 0x10) &&      // DAC clock source = PLL
      dacWrite(20, 0x00) &&      // PLL P = 1
      dacWrite(21, 0x20) &&      // PLL J = 32
      dacWrite(22, 0x00) && dacWrite(23, 0x00) && // PLL D = 0000
      dacWrite(24, 0x01) &&      // PLL R = 2
      dacWrite(27, 0x01) &&      // DSP divider = 2
      dacWrite(28, 0x0F) &&      // DAC divider = 16
      dacWrite(29, 0x03) &&      // NCP divider = 4
      dacWrite(30, 0x07) &&      // OSR divider = 8
      dacWrite(34, 0x00) &&      // single-speed fS, 8x interpolation
      dacWrite(35, 0x04) && dacWrite(36, 0x00) && // IDAC = 1024
      dacWrite(37, 0x1A) &&      // ignore absent SCK, manual dividers
      dacWrite(40, 0x00) &&      // 16-bit I2S
      dacWrite(61, 48) && dacWrite(62, 48) && // fixed 0-dB volume
      dacWrite(19, 0x01) && dacWrite(19, 0x00) && // resync clock tree
      dacWrite(2, 0x00);         // normal operation when BCK/LRCK arrive
}
void hardwareBegin() {
  const int sda = board_config::PCM5122_I2C_SDA_PIN;
  const int scl = board_config::PCM5122_I2C_SCL_PIN;
  dacConfigured = sda >= 0 || scl >= 0;
  if (dacConfigured) {
    // Reserve battery pins only when that hardware is enabled. This board has
    // no INA236 and reuses GPIO21 for the DAC on Wire1.
    const bool batteryConflict = board_config::BATTERY_MONITOR_ENABLED &&
        (sda == board_config::BATTERY_I2C_SDA_PIN || sda == board_config::BATTERY_I2C_SCL_PIN ||
         scl == board_config::BATTERY_I2C_SDA_PIN || scl == board_config::BATTERY_I2C_SCL_PIN);
    dacOkay = sda >= 0 && scl >= 0 && sda != scl && !batteryConflict;
#ifdef ESP32
    // Software open-drain I2C: the ESP32 I2C peripheral timed out on every
    // data transfer on this PCB (see docs/tpa3126-board.md).
    if (dacOkay) dacOkay = soft_i2c::begin(sda, scl, 50000);
#else
    if (dacOkay) dacOkay = Wire1.begin(sda, scl, 100000);
    Wire1.setTimeOut(10);
#endif
    if (dacOkay) dacOkay = dacProgram();
    if (!dacOkay) {
      con->printf("[dsp] PCM5122 setup failed at register %d (I2C error %d: %s); DSP output held at zero. Try 'dsp i2ctest'\n",
                    lastI2cRegister, lastI2cError, i2cErrorName(lastI2cError));
#ifdef ESP32
      const auto &f = soft_i2c::lastFailure();
      con->printf("[dsp] soft-I2C failure: byte %d bit %d, SDA=%s SCL=%s\n", f.stage, f.bit,
                    soft_i2c::sdaHigh() ? "HIGH" : "LOW", soft_i2c::sclHigh() ? "HIGH" : "LOW");
#endif
    }
    else con->printf("[dsp] PCM5122 ACK address=0x%02X SDA=%d SCL=%d; 3-wire BCK-PLL, 16-bit I2S, 0 dB, soft mute requested\n",
                       board_config::PCM5122_I2C_ADDRESS, sda, scl);
  }
  const int pin = board_config::VOLUME_ADC_PIN;
  // ADC2 cannot be used reliably with Wi-Fi; ADC1 on classic ESP32 is 32..39.
  potEnabled = pin >= 32 && pin <= 39 &&
      pin != board_config::WIFI_STATUS_LED_PIN && pin != board_config::BT_STATUS_LED_PIN &&
      board_config::VOLUME_ADC_MAX > board_config::VOLUME_ADC_MIN;
  if (pin >= 0 && !potEnabled) {
    dacOkay = false;
    con->println("[dsp] invalid/conflicting volume ADC configuration; output held at zero");
  }
  if (potEnabled) {
    analogReadResolution(12);
    analogSetPinAttenuation(pin, ADC_11db);
    masterDb = -80;  // never start at full volume while awaiting first ADC read
  }
}
// Internal RAM is what Wi-Fi, Bluetooth and the network stacks allocate from;
// when it runs out they fail quietly (dropped packets, stalled streams).
void memoryReport() {
#ifdef ESP32
  con->printf("[dsp] internal RAM free=%u min=%u largest=%u bytes; PSRAM free=%u\n",
      unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
      unsigned(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
      unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
      unsigned(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
#endif
}

// Average DSP time since the previous report, as a share of real time on one core.
void loadReport() {
  memoryReport();
#ifdef ESP32
  loop_watch::report();
#endif
  {
    const uint32_t now = millis(), elapsed = now-serviceReportMs;
    if (serviceCalls && elapsed) {
      con->printf("[dsp] main loop: %.1f ms average, %lu ms longest gap over %.1f s (pot read every 20 ms)\n",
          float(elapsed)/serviceCalls, static_cast<unsigned long>(serviceMaxGapMs), elapsed/1000.0f);
    }
    serviceCalls = 0; serviceMaxGapMs = 0; serviceReportMs = now;
  }
  {
    // Loudest output sample since the last report: near 0 dBFS at full volume
    // means the digital chain is maxed and any further loudness is analog.
    const float peak = engine.takeOutputPeak();
    if (peak > 0) {
      con->printf("[dsp] output peak %.1f dBFS since the last report%s\n", 20*log10f(peak),
                    peak > 1 ? " (over full scale: clipped)" : "");
    }
  }
  const uint32_t us = busyUs.exchange(0), frames = busyFrames.exchange(0);
  const unsigned rate = requestedRate.load();
  if (!frames || !rate) {
    con->println("[dsp] load: no audio processed since the last report");
    return;
  }
  const float realUs = frames*1e6f/rate;
  con->printf("[dsp] load avg=%.1f%% of one core (%.0f us per 128 frames, budget %.0f us) over %.1f s\n",
      100*us/realUs, us*128.0f/frames, 128e6f/rate, realUs/1e6f);
}

#ifdef ESP32
// Offline cost of the active preset and of each enhancement stage, measured on
// a temporary engine with noise input, so no audio has to be playing. Runs in
// the caller's task (the main loop), on whichever core that is pinned to.
float benchConfig(Engine &e, const Config &c, unsigned rate, const int16_t *input, int16_t *output) {
  Prepared p;
  const char *error = nullptr;
  if (!prepare(c, rate, 0, -30, p, error)) return -1;
  e.setAllowed(false);
  e.process(input, output, 128, rate);  // fade to zero so the next bank is taken
  if (!e.publish(p)) return -1;
  e.process(input, output, 128, rate);
  e.setMaster(dbGain(-6));
  e.setAllowed(true);
  for (unsigned i = 0; i < 16; ++i) e.process(input, output, 128, rate);
  constexpr unsigned kBlocks = 100;
  const uint32_t start = micros();
  for (unsigned i = 0; i < kBlocks; ++i) e.process(input, output, 128, rate);
  return float(micros() - start)/(kBlocks*128);
}
void bench() {
  const unsigned rate = engine.appliedRate() ? engine.appliedRate() : requestedRate.load();
  void *engineMemory = heap_caps_malloc(sizeof(Engine), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  void *workspaceMemory = heap_caps_malloc(sizeof(Workspace), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!workspaceMemory) workspaceMemory = heap_caps_malloc(sizeof(Workspace), MALLOC_CAP_8BIT);
  int16_t input[256], output[256];  // 1 KB on the caller's stack
  if (!engineMemory || !workspaceMemory || !rate) {
    con->printf("[dsp-bench] cannot allocate a temporary engine: engine(%u B)=%s workspace(%u B)=%s rate=%u; "
        "internal free=%u largest=%u\n", unsigned(sizeof(Engine)), engineMemory ? "ok" : "FAILED",
        unsigned(sizeof(Workspace)), workspaceMemory ? "ok" : "FAILED", rate,
        unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
  } else {
    Engine *e = new (engineMemory) Engine;
    Workspace *w = new (workspaceMemory) Workspace{};
    e->begin(w);
    uint32_t seed = 1;
    for (unsigned i = 0; i < 256; ++i) { seed = seed*1664525u + 1013904223u; input[i] = int16_t(seed >> 17) - 16384; }
    Config base = config();
    base.loudness.enabled = base.bass.enabled = base.limiter.enabled = 0;
    Config limit = base, loud = base, vbass = base, all = base;
    limit.limiter.enabled = 1; loud.loudness.enabled = 1; vbass.bass.enabled = 1;
    all.limiter.enabled = all.loudness.enabled = all.bass.enabled = 1;
    const struct { const char *name; const Config *config; } runs[] = {
        {"filters only", &base}, {"+ limiter", &limit}, {"+ loudness", &loud},
        {"+ vbass", &vbass}, {"all stages", &all}, {"active preset", &config()}};
    const float budget = 1e6f/rate;
    con->printf("[dsp-bench] Fs=%u Hz, %.2f us per frame is 100%% of one core\n", rate, budget);
    for (const auto &run : runs) {
      const float us = benchConfig(*e, *run.config, rate, input, output);
      if (us < 0) con->printf("[dsp-bench] %-13s invalid at this rate\n", run.name);
      else con->printf("[dsp-bench] %-13s %.2f us/frame = %.1f%% of one core\n", run.name, us, 100*us/budget);
      delay(1);
    }
    e->~Engine();
  }
  heap_caps_free(workspaceMemory);
  heap_caps_free(engineMemory);
}
#else
void bench() { con->println("[dsp-bench] ESP32 only"); }
#endif

void enhancementStatus(const Config &c) {
  const Loudness &l = c.loudness;
  const VirtualBass &b = c.bass;
  const Limiter &m = c.limiter;
  con->printf("[dsp] loudness=%s ref=%.1f dB slope=%.2f bass=+%.1f dB @%.0f Hz treble=+%.1f dB @%.0f Hz now=+%.1f dB bass\n",
      l.enabled ? "on" : "off", l.referenceDb, l.slope, l.bassDb, l.bassHz, l.trebleDb, l.trebleHz,
      engine.loudnessBassDb());
  con->printf("[dsp] vbass=%s cutoff=%.0f Hz level=%.1f dB blend=%.2f (0=2nd, 1=3rd harmonic)\n",
      b.enabled ? "on" : "off", b.cutoffHz, b.levelDb, b.blend);
  con->printf("[dsp] limiter=%s threshold=%.1f dBFS release=%.0f ms lookahead=%u samples maxReduction=%.2f dB\n",
      m.enabled ? "on" : "off", m.thresholdDb, m.releaseMs, kLimiterLookahead,
      -20*log10f(fmaxf(engine.takeLimiterMinGain(), 1e-6f)));
}

void status() {
  const unsigned rate = requestedRate.load();
  const Config &c = config();
  con->printf("[dsp] schema=%u preset=%s source=%s routing=%s Fs=%u appliedFs=%u format=%s settings=%s unsaved=%s pending=%s\n",
      kSchema, kPresetNames[store.active], bluetooth ? "Bluetooth" : "Snapcast", bluetooth ? "0.5L+0.5R" :
      (route.load() == 1 ? "LEFT -> mono" : route.load() == 2 ? "RIGHT -> mono" : "stereo -> 0.5L+0.5R"),
      rate, engine.appliedRate(), validFormat.load() ? "stereo16" : "unsupported: ZERO", configState,
      unsaved ? "yes" : "no", (dirty || engine.pending()) ? "yes" : "no");
  con->printf("[dsp] HIGH=%s LOW=%s masterTarget=%.2f dB control=%s ADC=%d filtered=%.1f gate=%s headroom=%.2f dB\n",
      c.highRight ? "RIGHT" : "LEFT", c.highRight ? "LEFT" : "RIGHT",
      masterDb, potEnabled ? "pot" : "shell", adcRaw, potFiltered, outputGateOpen ? "open" : "closed",
      20*log10f(appliedHeadroom));
  con->printf("[dsp] I2C=%s DAC=%s coefficients=%s outputStarted=%s stop=%s ready=%s tone=%.1f Hz %.1f dBFS (never saved)\n",
      dacConfigured ? "configured" : "disabled", !dacOkay ? "FAULT/ZERO" : dacMuted ? "muted" : "released",
      preparedValid ? "valid" : "INVALID/ZERO", started.load() ? "yes" : "no", stopped ? "yes" : "no",
      outputReadyState ? "yes" : "no", toneHz, toneDb);
  con->printf("[dsp] clips=%lu max128FrameBlock=%lu us engine=%u bytes\n",
      (unsigned long)engine.clipped(), (unsigned long)maxBlockUs.load(), unsigned(sizeof(engine)));
  loadReport();
  enhancementStatus(c);
  for (unsigned ch = 0; ch < 2; ++ch) {
    const auto &o = c.output[ch];
    const long samples = lroundf(o.delayMs*rate/1000);
    con->printf("[dsp] %s hpf=%s %.1f Hz lpf=%s %.1f Hz gain=%.2f dB mute=%s polarity=%s "
                  "delay=%.5f ms -> %ld samples (%.2f us at %u Hz)\n",
        ch == 0 ? "HIGH" : "LOW", passTypes[unsigned(o.highpass)], o.highpassHz,
        passTypes[unsigned(o.lowpass)], o.lowpassHz, o.gainDb, o.muted ? "on" : "off",
        o.inverted ? "invert" : "normal", o.delayMs, samples, samples*1e6f/rate, rate);
    for (unsigned i = 0; i < kPeqSlots; ++i) {
      const auto &p = o.peq[i];
      con->printf("  peq %u %s %s %.1f Hz Q=%.3f gain=%.2f dB\n", i+1,
          p.enabled ? "on" : "bypass", types[unsigned(p.type)], p.frequency, p.q, p.gainDb);
    }
  }
}
#ifdef ESP32
const char *byteName(int stage) {
  switch (stage) {
    case 0: return "address+W";
    case 1: return "register";
    case 2: return "data/address+R";
    case 3: return "read data";
    default: return "START/STOP";
  }
}
void lineLevels(const char *when) {
  con->printf("[i2ctest] %s: SDA=%s SCL=%s\n", when,
                soft_i2c::sdaHigh() ? "HIGH" : "LOW", soft_i2c::sclHigh() ? "HIGH" : "LOW");
}
void reportResult(const char *what, int error) {
  if (error == 0) {
    con->printf("[i2ctest] %-28s OK\n", what);
    return;
  }
  const auto &f = soft_i2c::lastFailure();
  con->printf("[i2ctest] %-28s FAIL error %d (%s) in %s byte, bit %d\n", what, error,
                i2cErrorName(error), byteName(f.stage), f.bit);
}
void scanBus(int sda, int scl) {
  soft_i2c::begin(sda, scl, 50000);
  unsigned found = 0;
  for (uint8_t address = 0x08; address < 0x78; ++address) {
    if (soft_i2c::probe(address) == 0) {
      con->printf("[dsp-scan] SDA=%d SCL=%d: device ACK at 0x%02X%s\n", sda, scl, address,
                    address == board_config::PCM5122_I2C_ADDRESS ? " (expected PCM5122)" : "");
      ++found;
    }
  }
  if (!found) con->printf("[dsp-scan] SDA=%d SCL=%d: no devices\n", sda, scl);
}
#endif
void i2cScan() {
#ifdef ESP32
  const int sda = board_config::PCM5122_I2C_SDA_PIN;
  const int scl = board_config::PCM5122_I2C_SCL_PIN;
  soft_i2c::begin(sda, scl, 50000);
  con->printf("[dsp-scan] idle levels (pads released, pull-ups only): SDA GPIO%d=%s SCL GPIO%d=%s\n",
                sda, soft_i2c::sdaHigh() ? "HIGH" : "LOW", scl, soft_i2c::sclHigh() ? "HIGH" : "LOW");
  scanBus(sda, scl);
  scanBus(scl, sda);  // in case SDA/SCL are swapped on the board
  soft_i2c::begin(sda, scl, 50000);
  con->println("[dsp-scan] done (software I2C, 50 kHz). 'dsp dac init' retries PCM5122 setup");
#else
  con->println("[dsp-scan] ESP32 only");
#endif
}
void i2cTest() {
#ifdef ESP32
  const int sda = board_config::PCM5122_I2C_SDA_PIN;
  const int scl = board_config::PCM5122_I2C_SCL_PIN;
  const uint8_t a = board_config::PCM5122_I2C_ADDRESS;
  for (uint32_t hz : {50000u, 10000u}) {
    soft_i2c::begin(sda, scl, hz);
    con->printf("[i2ctest] --- software I2C %lu Hz, SDA=%d SCL=%d ---\n",
                  static_cast<unsigned long>(hz), sda, scl);
    lineLevels("idle");
    reportResult("probe 0x4C", soft_i2c::probe(a));
    reportResult("write P0 R0 = 0x00", soft_i2c::writeRegister(a, 0, 0));
    lineLevels("after write");
    uint8_t v = 0;
    int e = soft_i2c::readRegister(a, 2, v);
    reportResult("read P0 R2 (standby)", e);
    if (!e) con->printf("[i2ctest]   R2 = 0x%02X\n", v);
    e = soft_i2c::readRegister(a, 118, v);
    reportResult("read P0 R118 (power state)", e);
    if (!e) con->printf("[i2ctest]   R118 = 0x%02X\n", v);
    lineLevels("after reads");
    con->printf("[i2ctest] clock stretching seen=%s\n", soft_i2c::stretchSeen() ? "YES" : "no");
  }
  soft_i2c::begin(sda, scl, 50000);
  con->println("[i2ctest] done");
#else
  con->println("[i2ctest] ESP32 only");
#endif
}
void dacReinit() {
  if (!dacConfigured) { con->println("[dsp] PCM5122 I2C disabled"); return; }
  lastI2cError = 0; lastI2cRegister = -1;
  dacMuted = true;
  dacOkay = dacProgram();
  if (dacOkay) {
    con->printf("[dsp] PCM5122 re-initialised OK at 0x%02X\n", board_config::PCM5122_I2C_ADDRESS);
  } else {
    con->printf("[dsp] PCM5122 re-init failed at register %d (I2C error %d: %s)\n",
                  lastI2cRegister, lastI2cError, i2cErrorName(lastI2cError));
  }
}
void help() {
  con->println("dsp status | dac | dac init | scan | i2ctest | help | save | defaults [all]");
  con->println("dsp preset | preset rew|original    (switch tuning; both are saved by 'dsp save')");
  con->println("dsp crossover <Hz>    (sets HIGH hpf and LOW lpf together) | map high-left|high-right");
  con->println("dsp high|low hpf|lpf <Hz> [lr2|bw2|lr4|bw4] | hpf|lpf off");
  con->println("dsp master <-80..0 dB> (only with the volume pot disabled; -80=mute)");
  con->println("dsp high|low gain <dB> | mute on|off | polarity normal|invert | delay <ms> | delayus <us>");
  con->println("dsp high|low peq <1..8> peak|lowshelf|highshelf <Hz> <Q> <dB>");
  con->println("dsp high|low peq <1..8> notch <Hz> <Q>");
  con->println("dsp high|low peq <1..8> on|off|clear | peq clear");
  con->println("dsp tone <Hz> [dBFS=-30] | tone off | pot log on|off | load | bench");
  con->println("dsp loud on|off | ref <-60..0 dB> | slope <0..1> | bass <0..12 dB> [Hz] | treble <0..12 dB> [Hz]");
  con->println("dsp vbass on|off | freq <40..250 Hz> | level <-30..6 dB> | blend <0..1>");
  con->println("dsp limit on|off | threshold <-24..0 dBFS> | release <10..2000 ms>");
}
bool number(const char *s, float &value) {
  if (!s || !*s) return false;
  char *end;
  value = strtof(s, &end);
  return *end == '\0' && std::isfinite(value);
}
}
void begin(bool isBluetooth) {
  bluetooth = isBluetooth;
  requestedRate.store(bluetooth ? 44100 : 48000);
  if (!workspace) {
#ifdef ESP32
    // Explicit external allocation: never consume the internal heap needed by
    // FreeRTOS stacks and I2S DMA, even if PSRAM is absent/exhausted.
    void *memory = heap_caps_malloc(sizeof(Workspace), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    void *memory = malloc(sizeof(Workspace));  // host tests
#endif
    if (memory) workspace = new (memory) Workspace{};
  }
  workspaceOkay = engine.begin(workspace);
  con->printf("[dsp] workspace=%s bytes=%u internal-engine=%u bytes\n",
      workspaceOkay ? "ready (PSRAM on ESP32)" : "FAILED/output ZERO",
      unsigned(sizeof(Workspace)), unsigned(sizeof(engine)));
  store = storeDefaults();
  configState = "defaults (missing/invalid NVS)";
  Preferences prefs;
  if (prefs.begin(kPrefsNamespace, true)) {
    // Temporary: a static buffer here would hold internal RAM for the whole run.
    const size_t length = prefs.getBytesLength(kPrefsKey);
    uint8_t *blob = length > 0 && length <= sizeof(Store) ? static_cast<uint8_t *>(malloc(length)) : nullptr;
    if (blob && prefs.getBytes(kPrefsKey, blob, length) == length) {
      switch (loadStore(blob, length, requestedRate.load(), store)) {
        case LoadResult::Loaded: configState = "NVS"; break;
        case LoadResult::Migrated:
          configState = "migrated older schema (dsp save to keep)";
          unsaved = true;
          break;
        case LoadResult::Invalid: break;
      }
    }
    free(blob);
    prefs.end();
  }
  // Tone lives outside Config and is always off at boot.
  toneHz = 0;
  hardwareBegin();
  masterUpdate();
  service();
}
void format(unsigned rate, unsigned channels, unsigned bits) {
  validFormat.store(channels == 2 && bits == 16 && rate >= 32000 && rate <= kMaxRate);
  requestedRate.store(rate);
}
void outputStarted(bool value) { started.store(value); }
void routing(unsigned mode) { route.store(mode); }
void process(const int16_t *input, int16_t *output, size_t frames) {
  const uint32_t start = micros();
  engine.process(input, output, frames, validFormat.load() ? requestedRate.load() : 0);
  const uint32_t duration = micros()-start;
  if (duration > maxBlockUs.load()) maxBlockUs.store(duration);
  busyUs.fetch_add(duration);
  busyFrames.fetch_add(frames);
}
void stop() {
  stopped = true;
  engine.setAllowed(false);
  outputReadyState = false;
  if (dacConfigured && dacOkay) dacOkay = dacWrite(0, 0) && dacWrite(3, 0x11);
  dacMuted = true;
}
void service() {
  {
    const uint32_t now = millis();
    if (serviceLastMs && now-serviceLastMs > serviceMaxGapMs) serviceMaxGapMs = now-serviceLastMs;
    serviceLastMs = now;
    if (!serviceReportMs) serviceReportMs = now;
    ++serviceCalls;
  }
  if (!workspaceOkay) { outputReadyState = false; engine.setAllowed(false); return; }
  const unsigned rate = requestedRate.load();
  if ((dirty || rate != compiledRate) && !engine.pending() && validFormat.load()) {
    Prepared prepared;
    const char *error = nullptr;
    if (prepare(config(), rate, toneHz, toneDb, prepared, error)) {
      engine.publish(prepared);
      appliedHeadroom = prepared.headroom;
      preparedValid = true;
      compiledRate = rate;
      dirty = false;
    } else {
      // A lower negotiated rate can invalidate a saved high-frequency filter.
      // Stay silent until corrected; never silently replace a tuned crossover.
      engine.setAllowed(false);
      outputReadyState = false;
      preparedValid = false;
      if (compiledRate != rate || dirty) con->printf("[dsp] output ZERO: %s\n", error);
      compiledRate = rate;
      dirty = false;
      return;
    }
  }
  if (potEnabled && millis()-lastPotMs >= 20) {
    lastPotMs = millis();
    adcRaw = analogRead(board_config::VOLUME_ADC_PIN);
    // Median of the last three readings rejects a single-sample wiper dropout
    // (a worn or dirty track reads 0 for one sample); an unplugged wiper still
    // reads 0 continuously and mutes.
    potHistory[0] = potHistory[1]; potHistory[1] = potHistory[2]; potHistory[2] = adcRaw;
    if (potHistory[0] < 0) potHistory[0] = potHistory[1] = adcRaw;
    const int a = potHistory[0], b = potHistory[1], c = potHistory[2];
    const int median = a > b ? (b > c ? b : (a > c ? c : a)) : (a > c ? a : (b > c ? c : b));
    // 0.5 per 20 ms settles in ~80 ms; the median already removes dropouts,
    // and the 0.5 dB update hysteresis keeps ADC noise from chattering.
    potFiltered += 0.5f*(median-potFiltered);
    const float position = fmaxf(0, fminf(1, (potFiltered-board_config::VOLUME_ADC_MIN)/
        (board_config::VOLUME_ADC_MAX-board_config::VOLUME_ADC_MIN)));
    const float db = position <= 0.02f ? -80 : board_config::VOLUME_MIN_DB*(1-position)/0.98f;
    if (fabsf(db-masterDb) >= 0.5f || (db == -80 && masterDb != -80) || (position > 0.995f && masterDb != 0)) {
      masterDb = position > 0.995f ? 0 : db;
      masterUpdate();
    }
    // Bench-friendly live indication without flooding the UART/audio tasks.
    // Report the first sample, then at most four times per second while the
    // filtered position moves by at least 2% of travel, so ADC jitter at rest
    // stays quiet. 'dsp pot log off' silences it entirely.
    const uint32_t now = millis();
    const int filteredRaw = static_cast<int>(lroundf(potFiltered));
    const int potStep = (board_config::VOLUME_ADC_MAX - board_config::VOLUME_ADC_MIN) / 50;
    if (potLogEnabled && (lastPotReportRaw < 0 ||
        (now-lastPotReportMs >= 250 && abs(filteredRaw-lastPotReportRaw) >= potStep))) {
      con->printf("[dsp-pot] GPIO%d raw=%d filtered=%.1f position=%.1f%% master=%.2f dB\n",
          board_config::VOLUME_ADC_PIN, adcRaw, potFiltered, position*100, masterDb);
      lastPotReportMs = now;
      lastPotReportRaw = filteredRaw;
    }
  }
  const bool ready = preparedValid && !stopped && started.load() && validFormat.load() &&
      engine.appliedRate() == rate && compiledRate == rate && dacOkay;
  if (ready && dacMuted) {
    if (dacConfigured) dacOkay = dacWrite(0, 0) && dacWrite(3, 0);
    if (dacOkay) dacMuted = false;
    else con->println("[dsp] DAC unmute failed; output held at zero");
  }
  outputReadyState = ready && dacOkay && !dacMuted;
  engine.setAllowed(ready && dacOkay);
}
bool outputReady() { return outputReadyState; }
void setOutputGate(bool open) {
  if (outputGateOpen == open) return;
  outputGateOpen = open;
  masterUpdate();
}
void command(char *line) {
  char *tokens[12] = {};
  unsigned n = 0;
  char *context = nullptr;
  for (char *s = strtok_r(line, " \t", &context); s; s = strtok_r(nullptr, " \t", &context)) {
    if (n == 12) { con->println("[dsp] too many arguments"); return; }
    tokens[n++] = s;
  }
  auto eq = [&](unsigned i, const char *s) { return i < n && strcmp(tokens[i], s) == 0; };
  if (!eq(0, "dsp")) { con->println("[dsp] expected 'dsp'; use dsp help"); return; }
  if (n == 1 || (n == 2 && eq(1, "help"))) { help(); return; }
  if (n == 2 && eq(1, "status")) { status(); return; }
  if (n == 2 && eq(1, "load")) { loadReport(); return; }
  if (n == 2 && eq(1, "bench")) { bench(); return; }
  if (n == 2 && eq(1, "dac")) { dacStatus(); return; }
  if (n == 2 && eq(1, "scan")) { i2cScan(); return; }
  if (n == 4 && eq(1, "pot") && eq(2, "log") && (eq(3, "on") || eq(3, "off"))) {
    potLogEnabled = eq(3, "on");
    con->printf("[dsp-pot] live log %s\n", potLogEnabled ? "on" : "off");
    return;
  }
  if (n == 2 && eq(1, "i2ctest")) { i2cTest(); return; }
  if (n == 3 && eq(1, "dac") && eq(2, "init")) { dacReinit(); return; }
  if (n == 2 && eq(1, "preset")) {
    for (unsigned i = 0; i < kPresets; ++i) {
      con->printf("[dsp] preset %s%s\n", kPresetNames[i], i == store.active ? " (active)" : "");
    }
    return;
  }
  // Always allow the safety stop, even if a rate change invalidated the tuning.
  if (n == 3 && eq(1, "tone") && eq(2, "off")) {
    toneHz = 0;
    dirty = true;
    con->println("[dsp] tone off (runtime only)");
    return;
  }
  if (n == 2 && eq(1, "save")) {
    const char *error = nullptr;
    if (!validate(store, requestedRate.load(), error)) { con->printf("[dsp] %s\n", error); return; }
    Preferences prefs;
    bool saved = prefs.begin(kPrefsNamespace, false);
    if (saved) {
      saved = prefs.putBytes(kPrefsKey, &store, sizeof(store)) == sizeof(store);
      prefs.end();
    }
    if (saved) { unsaved = false; configState = "NVS"; }
    con->println(saved ? "[dsp] saved both presets and the active preset (tone excluded)" : "[dsp] NVS save FAILED");
    return;
  }

  Store next = store;
  Config &c = next.presets[next.active];
  float nextTone = toneHz, nextLevel = toneDb;
  bool okay = false, toneOnly = false, masterOnly = false;
  if (n == 2 && eq(1, "defaults")) {
    c = presetDefaults(next.active); nextTone = 0; okay = true;
  } else if (n == 3 && eq(1, "defaults") && eq(2, "all")) {
    const float master = next.masterDb;
    next = storeDefaults(); next.masterDb = master; nextTone = 0; okay = true;
  } else if (n == 3 && eq(1, "preset")) {
    for (unsigned i = 0; i < kPresets; ++i) if (eq(2, kPresetNames[i])) { next.active = i; okay = true; }
    if (!okay) { con->println("[dsp] unknown preset; use rew or original"); return; }
  } else if (n == 3 && eq(1, "crossover")) {
    float hz = 0;
    okay = number(tokens[2], hz);
    c.output[0].highpassHz = hz;
    c.output[1].lowpassHz = hz;
    if (c.output[0].highpass == PassType::Off) c.output[0].highpass = PassType::LR4;
    if (c.output[1].lowpass == PassType::Off) c.output[1].lowpass = PassType::LR4;
  } else if (n == 3 && eq(1, "master")) {
    if (potEnabled) { con->println("[dsp] master is owned by the volume pot"); return; }
    okay = number(tokens[2], next.masterDb);
    masterOnly = true;
  } else if (n == 3 && eq(1, "map")) {
    okay = eq(2, "high-left") || eq(2, "high-right");
    c.highRight = eq(2, "high-right");
  } else if (eq(1, "tone")) {
    toneOnly = true;
    if (n == 3 || n == 4) {
      nextLevel = -30;
      okay = number(tokens[2], nextTone) && nextTone > 0 && (n == 3 || number(tokens[3], nextLevel));
    }
  } else if (eq(1, "loud") && n >= 3) {
    Loudness &l = c.loudness;
    if (n == 3 && (eq(2, "on") || eq(2, "off"))) { l.enabled = eq(2, "on"); okay = true; }
    else if (n == 4 && eq(2, "ref")) okay = number(tokens[3], l.referenceDb);
    else if (n == 4 && eq(2, "slope")) okay = number(tokens[3], l.slope);
    else if ((n == 4 || n == 5) && eq(2, "bass"))
      okay = number(tokens[3], l.bassDb) && (n == 4 || number(tokens[4], l.bassHz));
    else if ((n == 4 || n == 5) && eq(2, "treble"))
      okay = number(tokens[3], l.trebleDb) && (n == 4 || number(tokens[4], l.trebleHz));
  } else if (eq(1, "vbass") && n >= 3) {
    VirtualBass &b = c.bass;
    if (n == 3 && (eq(2, "on") || eq(2, "off"))) { b.enabled = eq(2, "on"); okay = true; }
    else if (n == 4 && eq(2, "freq")) okay = number(tokens[3], b.cutoffHz);
    else if (n == 4 && eq(2, "level")) okay = number(tokens[3], b.levelDb);
    else if (n == 4 && eq(2, "blend")) okay = number(tokens[3], b.blend);
  } else if (eq(1, "limit") && n >= 3) {
    Limiter &m = c.limiter;
    if (n == 3 && (eq(2, "on") || eq(2, "off"))) { m.enabled = eq(2, "on"); okay = true; }
    else if (n == 4 && eq(2, "threshold")) okay = number(tokens[3], m.thresholdDb);
    else if (n == 4 && eq(2, "release")) okay = number(tokens[3], m.releaseMs);
  } else if (eq(1, "high") || eq(1, "low")) {
    auto &o = c.output[eq(1, "high") ? 0 : 1];
    if (n == 4 && eq(2, "gain")) okay = number(tokens[3], o.gainDb);
    else if (n == 4 && eq(2, "delay")) okay = number(tokens[3], o.delayMs);
    else if (n == 4 && eq(2, "delayus")) {
      float us = 0;
      okay = number(tokens[3], us);
      o.delayMs = us/1000;
    } else if (n == 4 && eq(2, "mute")) { okay = eq(3, "on") || eq(3, "off"); o.muted = eq(3, "on"); }
    else if (n == 4 && eq(2, "polarity")) {
      okay = eq(3, "normal") || eq(3, "invert");
      o.inverted = eq(3, "invert");
    } else if ((n == 4 || n == 5) && (eq(2, "hpf") || eq(2, "lpf"))) {
      const bool high = eq(2, "hpf");
      PassType &type = high ? o.highpass : o.lowpass;
      float &hz = high ? o.highpassHz : o.lowpassHz;
      if (n == 4 && eq(3, "off")) { type = PassType::Off; okay = true; }
      else if (number(tokens[3], hz)) {
        okay = true;
        if (n == 5) {
          okay = false;
          for (unsigned i = 1; i < 5; ++i) if (eq(4, passTypes[i])) { type = PassType(i); okay = true; }
        } else if (type == PassType::Off) {
          type = PassType::LR4;
        }
      }
    } else if (eq(2, "peq")) {
      if (n == 4 && eq(3, "clear")) { for (auto &p : o.peq) p = Peq{}; okay = true; }
      else if (n >= 5) {
        float slot;
        if (!number(tokens[3], slot) || slot < 1 || slot > kPeqSlots || floorf(slot) != slot) {
          con->println("[dsp] PEQ slot must be integer 1..8");
          return;
        }
        auto &p = o.peq[unsigned(slot) - 1];
        if (n == 5 && eq(4, "clear")) { p = Peq{}; okay = true; }
        else if (n == 5 && (eq(4, "on") || eq(4, "off"))) { p.enabled = eq(4, "on"); okay = true; }
        else {
          for (unsigned type = 0; type < 4; ++type) if (eq(4, types[type])) {
            const bool notch = type == 3;
            if (n == (notch ? 7u : 8u)) {
              p.type = FilterType(type);
              p.enabled = 1;
              p.gainDb = 0;
              okay = number(tokens[5], p.frequency) && number(tokens[6], p.q) &&
                  (notch || number(tokens[7], p.gainDb));
            }
          }
        }
      }
    }
  }
  if (!okay) { con->println("[dsp] invalid command/number; use dsp help"); return; }
  const char *error = nullptr;
  Prepared check;
  if (!validate(next, requestedRate.load(), error) ||
      !prepare(next.presets[next.active], requestedRate.load(), nextTone, nextLevel, check, error)) {
    con->printf("[dsp] %s\n", error);
    return;
  }
  store = next;
  toneHz = nextTone;
  toneDb = nextLevel;
  if (!toneOnly) { unsaved = true; configState = "RAM"; }
  // Every coefficient change is exchanged at zero output: fade 10 ms, swap,
  // clear filter state, fade 10 ms. Master changes only slew the gain.
  if (!masterOnly) dirty = true;
  masterUpdate();
  con->printf("[dsp] applied to preset '%s' in RAM (headroom %.2f dB); dsp save persists\n",
                kPresetNames[store.active], 20*log10f(check.headroom));
}
namespace {
// Writes to Serial and to a second sink, so a web command is still logged.
class TeePrint : public Print {
 public:
  explicit TeePrint(Print &copy) : copy_(copy) {}
  size_t write(uint8_t c) override {
    Serial.write(c);
    copy_.write(c);
    return 1;
  }
  size_t write(const uint8_t *buffer, size_t size) override {
    Serial.write(buffer, size);
    copy_.write(buffer, size);
    return size;
  }

 private:
  Print &copy_;
};
}  // namespace
void command(char *line, Print &copy) {
  TeePrint tee(copy);
  Print *previous = con;
  con = &tee;
  command(line);
  con = previous;
}
}  // namespace dsp_control
