#include "audio_dsp.h"
#include "channel_mode.h"
#include <cassert>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <thread>
#include <vector>

using namespace audio_dsp;
struct TestEngine : Engine {
  Workspace storage;
  void begin() { assert(Engine::begin(&storage)); }
};
using Complex = std::complex<double>;
constexpr double kPi = 3.141592653589793;
Complex response(const Prepared &p, unsigned ch, double hz) {
  const Complex z = std::polar(1.0, -2*kPi*hz/p.rate);
  Complex h = 1;
  for (unsigned i = 0; i < p.filterCount[ch]; ++i) {
    const auto &b = p.filters[ch][i];
    h *= (double(b.b0)+double(b.b1)*z+double(b.b2)*z*z)/
         (1.0+double(b.a1)*z+double(b.a2)*z*z);
  }
  return h;
}
double db(double x) { return 20*log10(x); }
Prepared make(Config c = presetDefaults(1), unsigned rate = 48000, float tone = 0) {
  Prepared p;
  const char *error;
  assert(prepare(c, rate, tone, -30, p, error));
  return p;
}
// Simple two-way LR4 crossover at fc, no subsonic, no delay.
Config lr4(float fc) {
  Config c;
  c.output[0].highpass = PassType::LR4; c.output[0].highpassHz = fc;
  c.output[1].lowpass = PassType::LR4; c.output[1].lowpassHz = fc;
  return c;
}
void run(Engine &e, int16_t *in, int16_t *out, unsigned blocks = 30, unsigned rate = 48000) {
  for (unsigned i=0; i<blocks; ++i) e.process(in, out, 128, rate);
}
// Runs a config with an internal test tone and returns `count` samples of one
// semantic output (HIGH = 0, LOW = 1; map high-left) after settling.
std::vector<double> capture(const Config &c, float toneHz, float toneDb, unsigned output,
                            float masterDb = 0, size_t count = 4800, unsigned settle = 150) {
  Prepared p;
  const char *error;
  assert(prepare(c, 48000, toneHz, toneDb, p, error));
  static TestEngine *e = nullptr;
  delete e;
  e = new TestEngine;
  e->begin(); e->publish(p); e->setMaster(dbGain(masterDb)); e->setAllowed(true);
  int16_t in[256] = {}, out[256];
  for (unsigned i = 0; i < settle; ++i) e->process(in, out, 128, 48000);
  std::vector<double> samples;
  while (samples.size() < count) {
    e->process(in, out, 128, 48000);
    for (unsigned k = 0; k < 128 && samples.size() < count; ++k) samples.push_back(out[2*k+output]);
  }
  return samples;
}
// Amplitude of one frequency (single-bin DFT over whole periods).
double amplitude(const std::vector<double> &x, double hz) {
  Complex sum = 0;
  for (size_t n = 0; n < x.size(); ++n) sum += x[n]*std::polar(1.0, -2*kPi*hz*n/48000);
  return 2*abs(sum)/x.size();
}
double peakOf(const std::vector<double> &x) {
  double peak = 0;
  for (double v : x) peak = std::max(peak, fabs(v));
  return peak;
}
// Schema 1 and 2 layouts, to build blobs as older firmware saved them.
struct V1Output { float gainDb, delayMs; uint8_t inverted, muted, reserved[2]; Peq peq[6]; };
struct V1Config { uint32_t schema; float crossoverHz, masterDb; uint8_t highRight, reserved[3]; V1Output output[2]; };
struct V2Config { uint8_t highRight, reserved[3]; OutputConfig output[2]; };
struct V2Store { uint32_t schema; float masterDb; uint8_t active, reserved[3]; V2Config presets[kPresets]; };
static_assert(sizeof(V1Config) == 232 && sizeof(V2Store) == 612, "legacy layouts");
int main() {
  // LR4: -6.02 dB per branch at Fc, branches in phase, flat magnitude sum.
  for (unsigned rate : {32000u, 44100u, 48000u, 96000u}) {
    for (float fc : {100.f, 2400.f, 3500.f, rate*0.45f}) {
      auto p = make(lr4(fc), rate);
      auto high = response(p, 0, fc), low = response(p, 1, fc);
      assert(fabs(abs(high)-0.5) < 0.0005 && fabs(abs(low)-0.5) < 0.0005);
      assert(fabs(arg(high/low)) < 0.001);
      for (unsigned i = 1; i < 100; ++i) {
        const double f = rate*0.49*i/100;
        assert(fabs(abs(response(p,0,f)+response(p,1,f))-1) < 0.002);
      }
    }
  }

  // REW preset: 3500 Hz LR4 both ways, 75 Hz BW4 woofer subsonic, tweeter delay.
  for (unsigned rate : {44100u, 48000u}) {
    auto rew = make(presetDefaults(0), rate);
    assert(rew.filterCount[0] == 2 && rew.filterCount[1] == 4);
    assert(rew.delays[0] == 2 && rew.delays[1] == 0);  // 0.04167 ms rounds to 2 samples
    assert(rew.headroom == 1);
    assert(fabs(db(abs(response(rew,0,3500)))+6.0206) < 0.01);
    // BW4 75 Hz: -3.01 dB at Fc, ~-24.1 dB an octave below, maximally flat.
    // The 3500 Hz LR4 low-pass is ~0 dB at these frequencies.
    assert(fabs(db(abs(response(rew,1,75)))+3.0103) < 0.02);
    assert(fabs(db(abs(response(rew,1,37.5)))+24.1) < 0.1);
    for (double f = 20; f < 20000; f *= 1.05) assert(abs(response(rew,1,f)) <= 1.0001);
    assert(fabs(db(abs(response(rew,1,300)))) < 0.1);
    // Woofer and tweeter still sum flat through the crossover, above the subsonic.
    for (double f = 500; f < rate*0.45; f *= 1.1)
      assert(fabs(abs(response(rew,0,f)+response(rew,1,f))-1) < 0.01);
  }
  auto p = make(lr4(2400));
  printf("48 kHz LR4 Fc: HIGH %.6f dB, LOW %.6f dB, phase delta %.6f deg\n",
      db(abs(response(p,0,2400))), db(abs(response(p,1,2400))),
      arg(response(p,0,2400)/response(p,1,2400))*180/kPi);
  // Original preset is the first bench tuning.
  auto original = make(presetDefaults(1));
  assert(original.filterCount[0] == 2 && original.filterCount[1] == 2 && original.delays[1] == 0);
  assert(fabs(abs(response(original,0,2400))-0.5) < 0.0005);

  // Independent crossover frequencies and alignments.
  Config split = lr4(3000);
  split.output[1].lowpassHz = 2000;
  split.output[1].lowpass = PassType::BW2;
  auto sp = make(split);
  assert(sp.filterCount[1] == 1 && fabs(db(abs(response(sp,1,2000)))+3.0103) < 0.01);
  assert(fabs(abs(response(sp,0,3000))-0.5) < 0.0005);
  split.output[1].lowpass = PassType::LR2;
  assert(fabs(abs(response(make(split),1,2000))-0.5) < 0.0005);

  // Eight PEQ slots per driver; PEQ responses (RBJ).
  const char *error;
  Config c = lr4(2400);
  for (unsigned i = 0; i < kPeqSlots; ++i) {
    c.output[1].peq[i].enabled = 1;
    c.output[1].peq[i].frequency = 100 + 100*i;
    c.output[1].peq[i].gainDb = -3;
  }
  assert(make(c).filterCount[1] == 2 + kPeqSlots);
  c = lr4(2400);
  c.output[1].peq[0].enabled=1; c.output[1].peq[0].frequency=1000; c.output[1].peq[0].gainDb=6;
  auto peak=make(c);
  assert(fabs(abs(response(peak,1,1000)/response(p,1,1000))-dbGain(6)) < 0.001);
  // Automatic headroom: the common input attenuation cancels the boost peak.
  const double boost = abs(response(peak,1,1000));
  assert(fabs(peak.headroom*boost - 1) < 0.01 && peak.headroom < dbGain(-5));
  c.output[1].peq[0].type=FilterType::Notch;
  auto notch = make(c);
  assert(abs(response(notch,1,1000)) < 0.00001 && notch.headroom == 1);
  for (auto type : {FilterType::LowShelf, FilterType::HighShelf}) {
    Config shelfConfig;  // no crossover, to measure the shelf alone
    shelfConfig.output[0].peq[0].enabled=1; shelfConfig.output[0].peq[0].gainDb=6;
    shelfConfig.output[0].peq[0].type=type;
    auto shelf=make(shelfConfig);
    const double f= type == FilterType::LowShelf ? 1 : 23999;
    assert(fabs(abs(response(shelf,0,f))-dbGain(6))<0.001);
    assert(fabs(shelf.headroom-dbGain(-6))<0.01);
  }
  // Trim and mute feed the headroom; muted outputs do not.
  Config trim = lr4(2400); trim.output[0].gainDb = 6;
  assert(fabs(make(trim).headroom-dbGain(-6)) < 0.01);
  trim.output[0].muted = 1;
  assert(make(trim).headroom == 1);

  // Validation.
  c=lr4(2400); c.output[0].highpassHz=24000; assert(!validate(c,48000,error));
  c=lr4(2400); c.output[0].highpassHz=10; assert(!validate(c,48000,error));
  c=lr4(2400); c.output[1].highpass=PassType::BW4; c.output[1].highpassHz=3000; assert(!validate(c,48000,error));
  c=lr4(2400); c.output[1].lowpass=PassType(9); assert(!validate(c,48000,error));
  c=lr4(2400); c.output[0].peq[7].q=0; assert(!validate(c,48000,error));
  c=lr4(2400); c.output[1].delayMs=10.01f; assert(!validate(c,48000,error));
  c=lr4(2400); c.highRight=2; assert(!validate(c,48000,error));
  Store s = storeDefaults();
  assert(validate(s,44100,error) && s.active == 0);
  s.masterDb=std::numeric_limits<float>::quiet_NaN(); assert(!validate(s,48000,error));
  s=storeDefaults(); s.schema=1; assert(!validate(s,48000,error));
  s=storeDefaults(); s.active=2; assert(!validate(s,48000,error));
  assert(!prepare(lr4(2400),48000,1000,-6,p,error));

  // Engine behaviour (original preset: no subsonic, so DC passes the LOW branch).
  int16_t in[256], out[256], swapped[256];
  Engine unavailable;
  assert(!unavailable.begin(nullptr));
  assert(!unavailable.publish(make()));
  unavailable.setAllowed(true);
  for (auto &x : out) x = 123;
  unavailable.process(in, out, 128, 48000);
  for (auto x : out) assert(x == 0);
  for (unsigned i=0;i<128;++i) { in[2*i]=12000; in[2*i+1]=-12000; }
  TestEngine e; e.begin(); e.publish(make());
  run(e,in,out); for (auto x:out) assert(x==0);  // startup held at zero
  e.setAllowed(true); run(e,in,out); for (auto x:out) assert(x==0);  // L+R cancellation
  app_config::routeStereo16(app_config::ChannelMode::Left,(uint8_t*)in,sizeof(in),(uint8_t*)in);
  run(e,in,out,100); assert(abs(out[255]-12000)<5 && abs(out[254])<5);
  Config right = presetDefaults(1); right.highRight=1;
  TestEngine other; other.begin(); other.publish(make(right)); other.setAllowed(true);
  run(other,in,swapped,100); assert(abs(swapped[254]-out[255])<5);
  // The REW preset's subsonic high-pass removes DC from the woofer.
  TestEngine sub; sub.begin(); sub.publish(make(presetDefaults(0))); sub.setAllowed(true);
  run(sub,in,swapped,400); assert(abs(swapped[255])<20 && abs(swapped[254])<5);
  // R selection occurs upstream; selecting an all-zero source cannot create programme output.
  for(unsigned i=0;i<128;++i) {in[2*i]=12000;in[2*i+1]=0;}
  app_config::routeStereo16(app_config::ChannelMode::Right,(uint8_t*)in,sizeof(in),(uint8_t*)in);
  run(e,in,out,100); for (auto x:out) assert(abs(x)<5);
  run(e,in,out,1,44100); for (auto x:out) assert(x==0); // rate mismatch
  // Integer delay/polarity and output map are semantic, before transport routing.
  Config delayed = presetDefaults(1); delayed.output[0].delayMs=1; delayed.output[1].inverted=1;
  auto dp=make(delayed); assert(dp.delays[0]==48 && dp.gains[1]==-1);
  TestEngine base, timeShift; base.begin(); timeShift.begin();
  base.publish(make()); timeShift.publish(dp); base.setAllowed(true);timeShift.setAllowed(true);
  run(base,in,out); run(timeShift,in,swapped);
  int16_t history[48]={};
  for(unsigned i=0;i<2000;++i) {
    int16_t impulse[2]={int16_t(i==0?10000:0),int16_t(i==0?10000:0)}, a[2],b[2];
    base.process(impulse,a,1,48000);timeShift.process(impulse,b,1,48000);
    assert(b[0]==history[i%48]);history[i%48]=a[0];assert(abs(int(b[1])+int(a[1]))<=1);
  }
  // A +6 dB trim no longer clips: automatic headroom attenuates the input.
  c=presetDefaults(1); c.output[1].gainDb=6;
  assert(e.publish(make(c))); assert(!e.publish(make()));
  for(auto &x:in)x=30000;
  const uint32_t clipsBefore = e.clipped();
  run(e,in,out,100); assert(e.clipped()==clipsBefore && abs(out[255]-30000)<20);
  c.output[1].muted=1;assert(e.publish(make(c)));run(e,in,out,100);assert(out[255]==0);
  TestEngine tone; tone.begin();tone.publish(make(lr4(2400),48000,2400));tone.setAllowed(true);
  for(auto &x:in)x=0;
  run(tone,in,out,100);int peakValue=0;for(auto x:out)peakValue=std::max(peakValue,abs(int(x)));
  assert(peakValue>490 && peakValue<525);
  assert(tone.publish(make()));run(tone,in,out,100);for(auto x:out)assert(x==0);
  // Settings changes fade through zero: no step larger than the programme slope.
  TestEngine glide; glide.begin(); glide.publish(make(presetDefaults(1))); glide.setAllowed(true);
  int16_t sine[256];
  unsigned phase = 0;
  auto fill = [&]{ for(unsigned i=0;i<128;++i){ sine[2*i]=sine[2*i+1]=int16_t(8000*sin(2*kPi*100*phase++/48000));} };
  for(unsigned i=0;i<50;++i){fill();glide.process(sine,out,128,48000);}
  assert(glide.publish(make(presetDefaults(0))));
  int previous = out[255], maxStep = 0;
  for(unsigned i=0;i<50;++i){
    fill();glide.process(sine,out,128,48000);
    for(unsigned k=0;k<128;++k){maxStep=std::max(maxStep,abs(out[2*k+1]-previous));previous=out[2*k+1];}
  }
  assert(maxStep < 200);  // a 100 Hz, 8000-peak sine moves at most ~105 per sample
  // Enhancement defaults: loudness and virtual bass off, limiter on at 0 dBFS.
  for (unsigned i = 0; i < kPresets; ++i) {
    const Config d = presetDefaults(i);
    assert(!d.loudness.enabled && !d.bass.enabled && d.limiter.enabled && d.limiter.thresholdDb == 0);
  }
  c=presetDefaults(0); c.loudness.referenceDb=1; assert(!validate(c,48000,error));
  c=presetDefaults(0); c.loudness.slope=1.5f; assert(!validate(c,48000,error));
  c=presetDefaults(0); c.loudness.bassDb=13; assert(!validate(c,48000,error));
  c=presetDefaults(0); c.bass.cutoffHz=30; assert(!validate(c,48000,error));
  c=presetDefaults(0); c.bass.blend=1.1f; assert(!validate(c,48000,error));
  c=presetDefaults(0); c.limiter.thresholdDb=-30; assert(!validate(c,48000,error));
  c=presetDefaults(0); c.limiter.releaseMs=5; assert(!validate(c,48000,error));

  // Limiter: a 10 kHz tone at -12 dBFS in the tweeter, threshold -20 dBFS.
  {
    Config lim = presetDefaults(1); lim.limiter.thresholdDb = -20;
    const double limited = peakOf(capture(lim, 10000, -12, 0));
    assert(limited <= 0.1*32768*1.01 && limited > 0.1*32768*0.95);
    lim.limiter.enabled = 0;
    const double open = peakOf(capture(lim, 10000, -12, 0));
    assert(fabs(open - dbGain(-12)*32768) < 0.02*open);
    printf("limiter: -12 dBFS tone -> %.2f dBFS at a -20 dBFS threshold (%.2f dBFS off)\n",
        db(limited/32768), db(open/32768));
  }
  // Limiter look-ahead adds exactly kLimiterLookahead samples and is transparent
  // below the threshold.
  {
    Config open = presetDefaults(1); open.limiter.enabled = 0;
    TestEngine a, b; a.begin(); b.begin();
    a.publish(make(open)); b.publish(make(presetDefaults(1)));
    a.setAllowed(true); b.setAllowed(true);
    int16_t z[256] = {}, o[256];
    run(a,z,o); run(b,z,o);
    std::vector<int16_t> history(kLimiterLookahead, 0);
    for (unsigned i = 0; i < 1000; ++i) {
      int16_t impulse[2] = {int16_t(i==0?20000:0), int16_t(i==0?20000:0)}, x[2], y[2];
      a.process(impulse,x,1,48000); b.process(impulse,y,1,48000);
      assert(y[1] == history[i%kLimiterLookahead]); history[i%kLimiterLookahead] = x[1];
    }
    assert(b.takeLimiterMinGain() == 1);
  }

  // Output peak meter: a -12 dBFS tone through the flat path reads -12 dBFS.
  {
    Config flat; flat.limiter.enabled = 0;
    TestEngine e; e.begin(); e.publish(make(flat, 48000, 1000)); e.setAllowed(true);
    int16_t z[256] = {}, o[256];
    run(e, z, o, 60);
    e.takeOutputPeak();
    run(e, z, o, 20);
    const float peak = e.takeOutputPeak();
    assert(fabs(db(peak) - (-30)) < 0.1 && e.takeOutputPeak() == 0);
    printf("peak meter: -30 dBFS tone reads %.2f dBFS\n", db(peak));
  }
  // The sliding-maximum queue matches a brute-force scan of the look-ahead
  // window (the original implementation) on loud noise that keeps it limiting.
  {
    Config flat;  // no filters, no delay: both outputs are the mono signal
    flat.limiter.thresholdDb = -6; flat.limiter.releaseMs = 50;
    Config open = flat; open.limiter.enabled = 0;
    const Prepared lp = make(flat);
    TestEngine a, b; a.begin(); b.begin();
    a.publish(make(open)); b.publish(lp); a.setAllowed(true); b.setAllowed(true);
    float peaks[kLimiterLookahead] = {}, delayed[kLimiterLookahead] = {}, gain = 1;
    unsigned position = 0, seed = 12345, compared = 0;
    int worst = 0;
    for (unsigned block = 0; block < 200; ++block) {
      int16_t in[256], x[256], y[256];
      for (unsigned k = 0; k < 128; ++k) {
        seed = seed*1664525u + 1013904223u;
        // Bursts and decays so both attack and release paths are exercised.
        const float level = (block/8)%2 ? 0.9f : 0.2f;
        in[2*k] = in[2*k+1] = int16_t((int(seed>>16) - 32768)*level);
      }
      a.process(in,x,128,48000); b.process(in,y,128,48000);
      for (unsigned k = 0; k < 128; ++k) {
        const float s = x[2*k]/32768.0f;
        float peak = fabsf(s);
        for (float p : peaks) peak = std::max(peak, p);
        const float required = peak > lp.limitThreshold ? lp.limitThreshold/peak : 1;
        gain += (required - gain)*(required < gain ? lp.limitAttack : lp.limitRelease);
        peaks[position] = fabsf(s);
        const float reference = delayed[position]*gain;
        delayed[position] = s;
        position = (position+1)%kLimiterLookahead;
        if (block >= 120) {
          worst = std::max(worst, abs(int(lrintf(reference*32768)) - y[2*k]));
          assert(y[2*k] == y[2*k+1]);
          ++compared;
        }
      }
    }
    assert(worst <= 2 && compared == 80*128 && b.takeLimiterMinGain() < 0.6f);
    printf("limiter queue vs brute-force scan: max difference %d LSB over %u samples\n", worst, compared);
  }

  // Loudness: boost follows the master level below the reference.
  {
    Config loud = presetDefaults(1);
    loud.loudness.enabled = 1; loud.loudness.referenceDb = 0; loud.loudness.slope = 0.2f;
    loud.loudness.bassDb = 6; loud.loudness.bassHz = 100; loud.loudness.trebleDb = 3;
    const Prepared lp = make(loud);
    float bassDb, trebleDb;
    loudnessBoost(lp, 0, bassDb, trebleDb); assert(bassDb == 0 && trebleDb == 0);
    loudnessBoost(lp, -10, bassDb, trebleDb); assert(fabs(bassDb-2) < 1e-4 && fabs(trebleDb-1) < 1e-4);
    loudnessBoost(lp, -60, bassDb, trebleDb); assert(bassDb == 6 && trebleDb == 3);
    loud.loudness.trebleDb = 0;
    // At -30 dB master the bass shelf is at its full +6 dB: compare a 30 Hz
    // tone with loudness on and off against the one-pole shelf response.
    const double on = peakOf(capture(loud, 30, -12, 1, -30));
    loud.loudness.enabled = 0;
    const double off = peakOf(capture(loud, 30, -12, 1, -30));
    const double a = 1 - exp(-2*kPi*100/48000.0), k = dbGain(6) - 1;
    const Complex z = std::polar(1.0, -2*kPi*30/48000.0);
    const double expected = abs(1.0 + k*a/(1.0 - (1-a)*z));
    assert(fabs(db(on/off) - db(expected)) < 0.15);
    printf("loudness: 30 Hz at -30 dB master boosted %.2f dB (expected %.2f dB)\n", db(on/off), db(expected));
  }

  // Virtual bass: a 40 Hz tone gains a 2nd (blend 0) or 3rd (blend 1) harmonic.
  {
    Config vb = presetDefaults(1);
    vb.bass.cutoffHz = 80; vb.bass.levelDb = 0;
    const auto dry = capture(vb, 40, -12, 1);
    vb.bass.enabled = 1; vb.bass.blend = 0;
    const auto second = capture(vb, 40, -12, 1);
    vb.bass.blend = 1;
    const auto third = capture(vb, 40, -12, 1);
    const double f0 = amplitude(dry, 40);
    assert(db(amplitude(dry, 80)/f0) < -50 && db(amplitude(dry, 120)/f0) < -50);
    const double h2 = db(amplitude(second, 80)/f0), h2x = db(amplitude(second, 120)/f0);
    const double h3 = db(amplitude(third, 120)/f0), h3x = db(amplitude(third, 80)/f0);
    printf("virtual bass: 2nd %.1f dB (3rd %.1f dB) | 3rd %.1f dB (2nd %.1f dB) re 40 Hz\n", h2, h2x, h3, h3x);
    assert(h2 > -6 && h2 < -1 && h2x < -20);
    assert(h3 > -6 && h3 < 0 && h3x < -20);
    assert(fabs(db(amplitude(second, 40)/f0)) < 0.5);
  }

  // Saved settings: current schema loads; schema 1 and 2 migrate.
  {
    Store current = storeDefaults(), out = storeDefaults();
    current.presets[0].output[1].gainDb = -3; current.presets[0].loudness.enabled = 1;
    assert(loadStore(&current, sizeof(current), 44100, out) == LoadResult::Loaded);
    assert(memcmp(&out, &current, sizeof(Store)) == 0);
    V2Store v2;
    memset(&v2, 0, sizeof(v2));
    v2.schema = 2; v2.masterDb = -5; v2.active = 1;
    for (unsigned i = 0; i < kPresets; ++i) {
      const Config d = presetDefaults(i);
      v2.presets[i].highRight = d.highRight;
      for (unsigned ch = 0; ch < 2; ++ch) v2.presets[i].output[ch] = d.output[ch];
    }
    v2.presets[0].output[1].gainDb = -3; v2.presets[0].output[0].delayMs = 0;
    assert(loadStore(&v2, sizeof(v2), 44100, out) == LoadResult::Migrated);
    assert(out.schema == kSchema && out.active == 1 && out.masterDb == -5);
    assert(out.presets[0].output[1].gainDb == -3 && out.presets[0].output[0].delayMs == 0);
    assert(out.presets[0].output[1].highpassHz == 75 && out.presets[1].output[0].highpassHz == 2400);
    assert(out.presets[0].limiter.enabled && !out.presets[0].loudness.enabled && !out.presets[1].bass.enabled);
    V1Config v1;
    memset(&v1, 0, sizeof(v1));
    v1.schema = 1; v1.crossoverHz = 2100; v1.masterDb = -10;
    for (unsigned ch = 0; ch < 2; ++ch) for (auto &q : v1.output[ch].peq) q = Peq{};
    v1.output[0].gainDb = -2; v1.output[1].inverted = 1;
    assert(loadStore(&v1, sizeof(v1), 44100, out) == LoadResult::Migrated);
    assert(out.active == 0 && out.masterDb == -10 && out.presets[1].output[0].highpassHz == 2100);
    assert(out.presets[1].output[1].lowpassHz == 2100 && out.presets[1].output[0].gainDb == -2);
    assert(out.presets[1].output[1].inverted == 1 && out.presets[0].output[0].highpassHz == 3500);
    const Store before = out;
    v2.schema = 3;
    assert(loadStore(&v2, sizeof(v2), 44100, out) == LoadResult::Invalid);
    assert(loadStore(&v2, 100, 44100, out) == LoadResult::Invalid);
    current.presets[1].limiter.releaseMs = 1;  // out of range
    assert(loadStore(&current, sizeof(current), 44100, out) == LoadResult::Invalid);
    assert(memcmp(&out, &before, sizeof(Store)) == 0);
  }

  // Stress the single-producer mailbox while the audio consumer runs.
  TestEngine concurrent; concurrent.begin(); concurrent.setAllowed(true);
  std::atomic<bool> done{false};
  std::thread producer([&]{for(unsigned i=0;i<2000;++i){Config v=presetDefaults(i%2);v.highRight=i%2;
    while(!concurrent.publish(make(v))) std::this_thread::yield();}done.store(true);});
  while(!done.load())concurrent.process(in,out,128,48000);
  producer.join();
  printf("DSP core checks passed; Engine=%zu Config=%zu Store=%zu Prepared=%zu bytes\n",
      sizeof(Engine),sizeof(Config),sizeof(Store),sizeof(Prepared));
}
