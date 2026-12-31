#include "ioexp_ch422g.h"

#include <Arduino.h>

#include "board_pins.h"
#include "i2c_bus.h"

namespace ch422g {
namespace {

// None of these registers is readable, so the driver is the only record of
// what the chip currently holds.
uint8_t g_mode = 0;
uint8_t g_io = 0;
uint8_t g_oc = 0;
uint32_t g_flip_us = 0;

}  // namespace

bool begin(uint8_t initial_io) {
  if (!i2c_bus::begin()) {
    return false;
  }
  // Hold the bus across both writes: between enabling the drivers and loading
  // the output register, the pins briefly drive whatever was left over from
  // the previous firmware, and nothing else should be talking meanwhile.
  i2c_bus::Lock guard;
  if (!guard.ok()) {
    return false;
  }
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_SET, MODE_IO_OE)) {
    return false;
  }
  g_mode = MODE_IO_OE;
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_IO, initial_io)) {
    return false;
  }
  g_io = initial_io;
  // OC3..OC0 low: both isolated outputs off.
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_OC, 0x00)) {
    return false;
  }
  g_oc = 0;
  return true;
}

bool writeIo(uint8_t value) {
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_IO, value)) {
    return false;
  }
  g_io = value;
  return true;
}

bool setIoBit(uint8_t bit, bool level) {
  if (bit > 7) {
    return false;
  }
  const uint8_t next = level ? (g_io | (1u << bit)) : (g_io & ~(1u << bit));
  return writeIo(next);
}

uint8_t ioShadow() { return g_io; }

bool writeOc(uint8_t value) {
  // Only the low nibble exists. Note the vendor driver's version of this call
  // also rewrites the mode register with `OD_EN & 0x00`, i.e. plain zero,
  // which silently clears IO_OE and drops every IO output. Do not port that.
  const uint8_t masked = value & 0x0F;
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_OC, masked)) {
    return false;
  }
  g_oc = masked;
  return true;
}

bool setOcBit(uint8_t bit, bool level) {
  if (bit > 3) {
    return false;
  }
  const uint8_t next = level ? (g_oc | (1u << bit)) : (g_oc & ~(1u << bit));
  return writeOc(next);
}

uint8_t ocShadow() { return g_oc; }

bool setOutputsEnabled(bool enabled) {
  const uint8_t next =
      enabled ? (g_mode | MODE_IO_OE) : (g_mode & ~MODE_IO_OE);
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_SET, next)) {
    return false;
  }
  g_mode = next;
  return true;
}

uint8_t modeShadow() { return g_mode; }

bool readPins(uint8_t *out) {
  // One lock for the whole flip. If another task got a transaction in while
  // the outputs were disabled it would see, and could act on, a board whose
  // control lines are all floating.
  i2c_bus::Lock guard;
  if (!guard.ok()) {
    return false;
  }

  const uint32_t started = micros();
  bool ok = setOutputsEnabled(false);
  if (ok) {
    // The datasheet requires a settle delay after a direction change before
    // the read is valid; the vendor example uses 1 ms and so do we.
    delay(1);
    ok = i2c_bus::probeRead(board::I2C_ADDR_CH422G_RD, out);
  }

  // Restore on every path, including the failing ones — leaving the board with
  // its reset and chip-select lines floating would be far worse than the read
  // failing. The output register survives IO_OE going low, but rewrite it
  // anyway so a partially-applied flip cannot leave a stale value latched.
  const bool restored_mode = setOutputsEnabled(true);
  const bool restored_io = writeIo(g_io);
  g_flip_us = micros() - started;

  return ok && restored_mode && restored_io;
}

uint32_t lastFlipMicros() { return g_flip_us; }

}  // namespace ch422g
