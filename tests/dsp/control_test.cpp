#include <cassert>
#include "../../src/dsp_control.cpp"
using namespace dsp_control;
void cmd(const char *s) {char b[192];strcpy(b,s);command(b);}
bool sameStore(const Store &a,const Store &b){return memcmp(&a,&b,sizeof(Store))==0;}
int main() {
  begin(false);
  assert(dacConfigured && dacOkay);
  // Boot defaults: rew preset active (3500 Hz LR4, 75 Hz BW4 woofer subsonic, tweeter delay).
  assert(store.active==0 && toneHz==0 && flashWrites==0);
  assert(config().output[0].highpass==PassType::LR4 && config().output[0].highpassHz==3500);
  assert(config().output[1].lowpass==PassType::LR4 && config().output[1].lowpassHz==3500);
  assert(config().output[1].highpass==PassType::BW4 && config().output[1].highpassHz==75);
  assert(config().output[0].delayMs>0.04f && config().output[1].delayMs==0);
  cmd("dsp preset original");assert(store.active==1 && config().output[0].highpassHz==2400);
  cmd("dsp crossover 1800");cmd("dsp map high-right");cmd("dsp high gain -3.5");
  cmd("dsp low delay 1.25");cmd("dsp high polarity invert");cmd("dsp low mute on");
  cmd("dsp high peq 2 lowshelf 900 0.707 -4");cmd("dsp high peq 2 off");
  cmd("dsp low peq 8 notch 350 3");cmd("dsp tone 1000");
  assert(config().highRight && config().output[0].gainDb==-3.5 && toneHz==1000 && toneDb==-30);
  assert(config().output[0].highpassHz==1800 && config().output[1].lowpassHz==1800);
  assert(config().output[1].peq[7].enabled && store.presets[0].output[0].highpassHz==3500);
  cmd("dsp high delayus 45");assert(fabsf(config().output[0].delayMs-0.045f)<1e-6f);
  cmd("dsp low hpf 60 bw4");assert(config().output[1].highpass==PassType::BW4 && config().output[1].highpassHz==60);
  cmd("dsp low hpf off");assert(config().output[1].highpass==PassType::Off);
  assert(flashWrites==0);cmd("dsp save");assert(flashWrites==1 && savedConfig.size()==sizeof(Store));
  auto expected=store;
  cmd("dsp defaults");assert(config().output[0].highpassHz==2400 && store.active==1 && toneHz==0 && flashWrites==1);
  cmd("dsp defaults all");assert(store.active==0 && config().output[0].highpassHz==3500);
  // Simulate fresh boot settings restore; mailbox itself is exercised in core test.
  begin(false);
  assert(sameStore(expected,store) && toneHz==0 && store.active==1);
  const auto before=store;
  for(const char *bad : {"dsp crossover nan","dsp high peq 1 peak 1000 0 6",
      "dsp high peq 1.5 clear","dsp low delay -1","dsp master 1","dsp high gain 7",
      "dsp tone 1000 0","dsp tone -1","dsp tone 0","dsp map left","dsp high peq 9 clear",
      "dsp preset other","dsp high lpf 1000 lr8","dsp high delayus 20000"}) cmd(bad);
  assert(sameStore(before,store) && toneHz==0);
  cmd("dsp high peq 2 on");assert(config().output[0].peq[1].enabled);
  cmd("dsp high peq clear");for(auto &p:config().output[0].peq)assert(!p.enabled);
  cmd("dsp low peq 8 clear");assert(!config().output[1].peq[7].enabled);
  cmd("dsp status");assert(Serial.output.find("HIGH=RIGHT")!=std::string::npos);
  assert(Serial.output.find("preset=original")!=std::string::npos);
  cmd("dsp dac");
  assert(Serial.output.find("[dsp-dac] readback=OK")!=std::string::npos);
  assert(Serial.output.find("ref=0x10 dacSrc=0x10 P=1 J=32 D=0 R=2 DDSP=2 DDAC=16 DNCP=4 DOSR=8 IDAC=1024 flex=0x1A")!=std::string::npos);
  // Playback has not started in this host test, so both soft-mute bits remain set.
  assert(Serial.output.find("mute=0x11 format=0x00 volumeL=0x30 volumeR=0x30")!=std::string::npos);
  // Enhancement stages are per preset, switchable and range-checked.
  cmd("dsp preset rew");
  cmd("dsp loud on");cmd("dsp loud ref -25");cmd("dsp loud slope 0.3");cmd("dsp loud bass 5 120");cmd("dsp loud treble 2 7000");
  assert(config().loudness.enabled && config().loudness.referenceDb==-25 && config().loudness.slope==0.3f);
  assert(config().loudness.bassDb==5 && config().loudness.bassHz==120 && config().loudness.trebleDb==2 && config().loudness.trebleHz==7000);
  cmd("dsp vbass on");cmd("dsp vbass freq 90");cmd("dsp vbass level -8");cmd("dsp vbass blend 0.3");
  assert(config().bass.enabled && config().bass.cutoffHz==90 && config().bass.levelDb==-8 && config().bass.blend==0.3f);
  cmd("dsp limit threshold -3");cmd("dsp limit release 300");cmd("dsp limit off");
  assert(!config().limiter.enabled && config().limiter.thresholdDb==-3 && config().limiter.releaseMs==300);
  assert(!store.presets[1].loudness.enabled && !store.presets[1].bass.enabled && store.presets[1].limiter.enabled);
  const auto tuned=store;
  for(const char *bad : {"dsp loud ref 3","dsp loud slope 2","dsp loud bass 20","dsp loud treble 3 500",
      "dsp vbass freq 20","dsp vbass level 9","dsp vbass blend 2","dsp limit threshold -40",
      "dsp limit release 1","dsp loud maybe","dsp vbass"}) cmd(bad);
  assert(sameStore(tuned,store));
  cmd("dsp status");
  assert(Serial.output.find("loudness=on ref=-25.0 dB")!=std::string::npos);
  assert(Serial.output.find("vbass=on cutoff=90 Hz")!=std::string::npos);
  assert(Serial.output.find("limiter=off threshold=-3.0 dBFS")!=std::string::npos);
  cmd("dsp save");cmd("dsp defaults all");begin(false);assert(sameStore(tuned,store));
  cmd("dsp defaults all");cmd("dsp preset original");
  // A woofer high-pass at or above its low-pass is rejected.
  cmd("dsp preset rew");const auto rew=store;
  cmd("dsp low hpf 5000");assert(sameStore(rew,store));
  // Corrupt or truncated NVS falls back to complete defaults.
  savedConfig[0]=99;store=Store{};begin(false);assert(sameStore(store,storeDefaults()));
  savedConfig.resize(3);store=Store{};begin(false);assert(sameStore(store,storeDefaults()));
  // A schema-1 blob (232 bytes) migrates into the 'original' preset, which stays active; rew keeps defaults.
  struct V1Output { float gainDb, delayMs; uint8_t inverted, muted, reserved[2]; Peq peq[6]; };
  struct V1Config { uint32_t schema; float crossoverHz, masterDb; uint8_t highRight, reserved[3]; V1Output output[2]; };
  static_assert(sizeof(V1Config) == 232, "schema 1 layout");
  V1Config legacy;
  memset(&legacy,0,sizeof(legacy));
  legacy.schema=1;legacy.crossoverHz=2100;legacy.masterDb=-10;
  legacy.output[0].gainDb=-2;legacy.output[1].delayMs=0.5f;legacy.output[1].inverted=1;
  for(unsigned ch=0;ch<2;++ch)for(auto &p:legacy.output[ch].peq)p=Peq{};
  legacy.output[1].peq[5].enabled=1;legacy.output[1].peq[5].frequency=300;
  savedConfig.assign((const uint8_t*)&legacy,(const uint8_t*)&legacy+sizeof(legacy));
  begin(false);
  assert(unsaved && store.active==1 && store.masterDb==-10);
  assert(store.presets[1].output[0].highpassHz==2100 && store.presets[1].output[1].lowpassHz==2100);
  assert(store.presets[1].output[0].gainDb==-2 && store.presets[1].output[1].inverted==1);
  assert(store.presets[1].output[1].peq[5].enabled && !store.presets[1].output[1].peq[6].enabled);
  const Store defaults=storeDefaults();
  assert(store.presets[1].limiter.enabled && !store.presets[1].loudness.enabled);
  assert(memcmp(&store.presets[0],&defaults.presets[0],sizeof(Config))==0);
  savedConfig.clear();store=Store{};begin(false);
  int16_t silence[256]={}, output[256];
  outputStarted(true);
  for(unsigned i=0;i<40;++i){process(silence,output,128);service();}
  // Valid at 48 kHz (0.45*Fs = 21.6 kHz) but not after a switch to 44.1 kHz.
  cmd("dsp crossover 21000");cmd("dsp tone 1000");
  for(unsigned i=0;i<40;++i){service();process(silence,output,128);}
  format(44100,2,16);service();assert(!preparedValid);
  for(unsigned i=0;i<3;++i){service();process(silence,output,128);for(auto x:output)assert(x==0);}
  cmd("dsp tone off");assert(toneHz==0);
  cmd("dsp defaults");
  for(unsigned i=0;i<40;++i){service();process(silence,output,128);}
  assert(preparedValid && engine.appliedRate()==44100);
  Wire1.ack = 2;  // Simulate missing DAC/address NACK.
  hardwareBegin();
  assert(!dacOkay);
  service();
  for (auto &x : silence) x = 12000;
  process(silence,output,128);
  for (auto x : output) assert(x == 0);
  Wire1.ack = 0;
  {  // A web command's replies reach both its own sink and Serial.
    struct Capture : Print {
      std::string text;
      using Print::write;
      size_t write(uint8_t c) override {text += char(c); return 1;}
    } web;
    Serial.output.clear();
    char line[] = "dsp high gain -2";
    command(line, web);
    assert(web.text.find("applied to preset") != std::string::npos);
    assert(Serial.output == web.text);
    Serial.output.clear();
    cmd("dsp tone off");
    assert(web.text.find("tone off") == std::string::npos && !Serial.output.empty());
  }
  puts("DSP shell, presets, schema-1 migration, NVS restore/defaults and tone-exclusion checks passed");
}
