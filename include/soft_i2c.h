#pragma once

#include <stdint.h>

// Open-drain bit-banged I2C master used for the PCM5122 on the TPA3126 board.
// The ESP32 hardware I2C peripheral timed out on every data transfer on this
// PCB; this driver detaches the pads from any peripheral, checks every ACK,
// recovers a stuck bus with nine clocks, and reports exactly where a transfer
// failed. Error codes match Arduino Wire::endTransmission():
//   0 ok, 2 address NACK, 3 data NACK, 4 bus not idle / lost arbitration,
//   5 SCL held low (timeout).
namespace soft_i2c {

struct Failure {
  int error = 0;
  int stage = -1;   // byte index within the transfer (0 = address byte)
  int bit = -1;     // bit 7..0 within that byte, -1 if at ACK/START/STOP
};

bool begin(int sdaPin, int sclPin, uint32_t hz = 50000);
int writeRegister(uint8_t address, uint8_t reg, uint8_t value);
int readRegister(uint8_t address, uint8_t reg, uint8_t &value);
int probe(uint8_t address);          // address-only write
bool recoverBus();                   // nine clocks + STOP; true if SDA released
bool sdaHigh();
bool sclHigh();
bool stretchSeen();
const Failure &lastFailure();

}  // namespace soft_i2c
