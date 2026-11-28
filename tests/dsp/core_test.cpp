#include "audio_dsp.h"
#include "channel_mode.h"
#include <cassert>
#include <cmath>
#include <complex>
#include <cstdio>
#include <limits>
#include <thread>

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
