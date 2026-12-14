#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#define LOW 0
#define HIGH 1
#define ADC_11db 3
using String = std::string;
struct Print {
  virtual ~Print() {}
  virtual size_t write(uint8_t c) = 0;
  virtual size_t write(const uint8_t *b, size_t n) {for (size_t i=0;i<n;i++) write(b[i]); return n;}
  size_t print(const char *s) {return write(reinterpret_cast<const uint8_t *>(s), strlen(s));}
  size_t println(const char *s) {return print(s)+write(uint8_t('\n'));}
  size_t println() {return write(uint8_t('\n'));}
  template<class... Args> size_t printf(const char *fmt, Args... args) {
    char b[2048]; snprintf(b,sizeof(b),fmt,args...); return print(b);
  }
};
struct SerialMock : Print {
  std::string output;
  using Print::write;
  size_t write(uint8_t c) override {output += char(c); return 1;}
};
static SerialMock Serial;
static uint32_t fakeMs=0;
inline uint32_t millis(){return fakeMs;}
inline uint32_t micros(){return fakeMs*1000;}
inline void analogReadResolution(int){}
inline void analogSetPinAttenuation(int,int){}
inline int analogRead(int){return 2048;}
