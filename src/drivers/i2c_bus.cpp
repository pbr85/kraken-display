#include "i2c_bus.h"

#include <Arduino.h>
#include <Wire.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "board_pins.h"

namespace i2c_bus {
namespace {

SemaphoreHandle_t g_mutex = nullptr;
bool g_ready = false;

}  // namespace

bool begin() {
  if (g_ready) {
    return true;
  }
  if (g_mutex == nullptr) {
    // Recursive: the CH422G's direction flip is a write-read-write that must
    // not be interleaved, so it holds a Lock across calls to the convenience
    // wrappers below — which take the same mutex themselves.
    g_mutex = xSemaphoreCreateRecursiveMutex();
    if (g_mutex == nullptr) {
      return false;
    }
  }
  if (!Wire.begin(board::PIN_I2C_SDA, board::PIN_I2C_SCL, board::I2C_FREQ_HZ)) {
    return false;
  }
  g_ready = true;
  return true;
}

Lock::Lock(uint32_t timeout_ms) : held_(false) {
  if (g_mutex == nullptr) {
    return;
  }
  held_ = xSemaphoreTakeRecursive(g_mutex, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

Lock::~Lock() {
  if (held_) {
    xSemaphoreGiveRecursive(g_mutex);
  }
}

bool probeWrite(uint8_t addr) {
  Lock guard;
  if (!guard.ok()) {
    return false;
  }
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

bool probeRead(uint8_t addr, uint8_t *out) {
  Lock guard;
  if (!guard.ok()) {
    return false;
  }
  if (Wire.requestFrom(addr, static_cast<uint8_t>(1)) != 1) {
    return false;
  }
  const int value = Wire.read();
  if (out != nullptr) {
    *out = static_cast<uint8_t>(value);
  }
  return true;
}

bool write(uint8_t addr, const uint8_t *data, size_t len) {
  Lock guard;
  if (!guard.ok()) {
    return false;
  }
  Wire.beginTransmission(addr);
  if (len > 0 && Wire.write(data, len) != len) {
    Wire.endTransmission();
    return false;
  }
  return Wire.endTransmission() == 0;
}

bool writeByte(uint8_t addr, uint8_t value) { return write(addr, &value, 1); }

bool writeRead(uint8_t addr, const uint8_t *wr, size_t wlen, uint8_t *rd,
               size_t rlen) {
  Lock guard;
  if (!guard.ok()) {
    return false;
  }
  Wire.beginTransmission(addr);
  if (Wire.write(wr, wlen) != wlen) {
    Wire.endTransmission();
    return false;
  }
  // false = repeated start, keeping the bus so the register pointer we just
  // set is still the one being read from.
  if (Wire.endTransmission(false) != 0) {
    return false;
  }
  if (Wire.requestFrom(addr, static_cast<uint8_t>(rlen)) != rlen) {
    return false;
  }
  for (size_t i = 0; i < rlen; ++i) {
    rd[i] = static_cast<uint8_t>(Wire.read());
  }
  return true;
}

bool read(uint8_t addr, uint8_t *data, size_t len) {
  Lock guard;
  if (!guard.ok()) {
    return false;
  }
  if (Wire.requestFrom(addr, static_cast<uint8_t>(len)) != len) {
    return false;
  }
  for (size_t i = 0; i < len; ++i) {
    data[i] = static_cast<uint8_t>(Wire.read());
  }
  return true;
}

}  // namespace i2c_bus
