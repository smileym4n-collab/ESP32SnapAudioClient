#include "soft_i2c.h"

#ifdef ESP32

#include <Arduino.h>
#include <driver/gpio.h>

namespace soft_i2c {
namespace {

gpio_num_t sda = GPIO_NUM_NC;
gpio_num_t scl = GPIO_NUM_NC;
uint32_t halfUs = 10;
bool stretched = false;
Failure failure;

constexpr uint32_t kStretchTimeoutUs = 2000;

void releaseSda() { gpio_set_level(sda, 1); }
void lowSda() { gpio_set_level(sda, 0); }
void lowScl() { gpio_set_level(scl, 0); }
bool readSda() { return gpio_get_level(sda) != 0; }
void wait() { delayMicroseconds(halfUs); }

// Release SCL and wait for it to rise (a slave may stretch the clock).
bool releaseScl() {
  gpio_set_level(scl, 1);
  const uint32_t start = micros();
  while (gpio_get_level(scl) == 0) {
    if (micros() - start > kStretchTimeoutUs) return false;
  }
  if (micros() - start > 3) stretched = true;
  return true;
}

void configurePin(gpio_num_t pin) {
  gpio_reset_pin(pin);
  gpio_set_pull_mode(pin, GPIO_FLOATING);  // board has 4k7 pull-ups
  gpio_set_level(pin, 1);
  // INPUT_OUTPUT_OD routes the plain GPIO output signal to the pad, which
  // detaches any I2C/I2S peripheral that previously owned it.
  gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT_OD);
}

int fail(int error, int stage, int bit) {
  failure.error = error;
  failure.stage = stage;
  failure.bit = bit;
  return error;
}

int start() {
  releaseSda();
  if (!releaseScl()) return fail(5, -1, -1);
  wait();
  if (!readSda()) {
    if (!recoverBus()) return fail(4, -1, -1);
  }
  lowSda();
  wait();
  lowScl();
  wait();
  return 0;
}

int repeatedStart() {
  releaseSda();
  wait();
  if (!releaseScl()) return fail(5, -1, -1);
  wait();
  if (!readSda()) return fail(4, -1, -1);
  lowSda();
  wait();
  lowScl();
  wait();
  return 0;
}

void stop() {
  lowSda();
  wait();
  releaseScl();
  wait();
  releaseSda();
  wait();
}

// 0 ACK, 1 NACK, 4 lost arbitration, 5 SCL held low.
int writeByte(uint8_t value, int stage) {
  for (int bit = 7; bit >= 0; --bit) {
    const bool one = (value >> bit) & 1;
    if (one) releaseSda(); else lowSda();
    wait();
    if (!releaseScl()) return fail(5, stage, bit);
    if (one && !readSda()) {
      lowScl();
      return fail(4, stage, bit);
    }
    wait();
    lowScl();
  }
  releaseSda();
  wait();
  if (!releaseScl()) return fail(5, stage, -1);
  const bool ack = !readSda();
  wait();
  lowScl();
  wait();
  return ack ? 0 : 1;
}

int readByte(bool ack, uint8_t &value, int stage) {
  value = 0;
  releaseSda();
  for (int bit = 7; bit >= 0; --bit) {
    wait();
    if (!releaseScl()) return fail(5, stage, bit);
    if (readSda()) value |= static_cast<uint8_t>(1u << bit);
    wait();
    lowScl();
  }
  if (ack) lowSda(); else releaseSda();
  wait();
  if (!releaseScl()) return fail(5, stage, -1);
  wait();
  lowScl();
  releaseSda();
  wait();
  return 0;
}

int sendAddress(uint8_t address, bool read, int stage) {
  const int r = writeByte(static_cast<uint8_t>((address << 1) | (read ? 1 : 0)), stage);
  if (r == 1) return fail(2, stage, -1);
  return r;
}

int sendData(uint8_t value, int stage) {
  const int r = writeByte(value, stage);
  if (r == 1) return fail(3, stage, -1);
  return r;
}

}  // namespace

bool begin(int sdaPin, int sclPin, uint32_t hz) {
  if (sdaPin < 0 || sclPin < 0 || sdaPin == sclPin) return false;
  sda = static_cast<gpio_num_t>(sdaPin);
  scl = static_cast<gpio_num_t>(sclPin);
  halfUs = hz ? (500000 / hz) : 10;
  if (halfUs < 2) halfUs = 2;
  configurePin(sda);
  configurePin(scl);
  delayMicroseconds(50);
  failure = Failure{};
  stretched = false;
  recoverBus();
  return true;
}

bool recoverBus() {
  releaseSda();
  for (int i = 0; i < 9 && !readSda(); ++i) {
    lowScl();
    wait();
    if (!releaseScl()) return false;
    wait();
  }
  stop();
  return readSda() && gpio_get_level(scl) != 0;
}

int probe(uint8_t address) {
  failure = Failure{};
  int r = start();
  if (r == 0) r = sendAddress(address, false, 0);
  stop();
  return r;
}

int writeRegister(uint8_t address, uint8_t reg, uint8_t value) {
  failure = Failure{};
  int r = start();
  if (r == 0) r = sendAddress(address, false, 0);
  if (r == 0) r = sendData(reg, 1);
  if (r == 0) r = sendData(value, 2);
  stop();
  return r;
}

int readRegister(uint8_t address, uint8_t reg, uint8_t &value) {
  failure = Failure{};
  int r = start();
  if (r == 0) r = sendAddress(address, false, 0);
  if (r == 0) r = sendData(reg, 1);
  if (r == 0) r = repeatedStart();
  if (r == 0) r = sendAddress(address, true, 2);
  if (r == 0) r = readByte(false, value, 3);
  stop();
  return r;
}

bool sdaHigh() { return gpio_get_level(sda) != 0; }
bool sclHigh() { return gpio_get_level(scl) != 0; }
bool stretchSeen() { return stretched; }
const Failure &lastFailure() { return failure; }

}  // namespace soft_i2c

#endif  // ESP32
