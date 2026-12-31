#include "rtc_pcf85063.h"

#include <Arduino.h>
#include <stdio.h>

#include "board_pins.h"
#include "i2c_bus.h"

namespace rtc {
namespace {

// Register map from the vendor's rtc_pcf85063a.h (docs/README.md).
constexpr uint8_t REG_CTRL_1 = 0x00;
constexpr uint8_t REG_RAM = 0x03;
constexpr uint8_t REG_SECONDS = 0x04;

constexpr uint8_t CTRL1_STOP = 0x20;
// Bit 1 is 12_24 (0 = 24 hour). The vendor header omits it, but its list has
// gaps at exactly bits 6, 3 and 1, and the datasheet fills them in.
constexpr uint8_t CTRL1_12_24 = 0x02;

// Bit 7 of the seconds register: oscillator stopped, so the time is invalid.
constexpr uint8_t SECONDS_OS = 0x80;

bool g_os_flag = false;

uint8_t fromBcd(uint8_t v) { return static_cast<uint8_t>((v >> 4) * 10 + (v & 0x0F)); }
uint8_t toBcd(uint8_t v) { return static_cast<uint8_t>(((v / 10) << 4) | (v % 10)); }

bool readRegs(uint8_t reg, uint8_t *out, size_t len) {
  return i2c_bus::writeRead(board::I2C_ADDR_RTC, &reg, 1, out, len);
}

bool writeReg(uint8_t reg, uint8_t value) {
  const uint8_t buf[2] = {reg, value};
  return i2c_bus::write(board::I2C_ADDR_RTC, buf, 2);
}

}  // namespace

bool begin() {
  uint8_t ctrl1 = 0;
  if (!readRegs(REG_CTRL_1, &ctrl1, 1)) {
    return false;
  }
  // Clear STOP so the clock runs, and force 24-hour mode. Everything else in
  // Control_1 is left as found — the capacitor-select bit in particular is a
  // board property (the crystal's load caps), not ours to change.
  const uint8_t wanted =
      static_cast<uint8_t>((ctrl1 & ~(CTRL1_STOP | CTRL1_12_24)));
  if (wanted != ctrl1 && !writeReg(REG_CTRL_1, wanted)) {
    return false;
  }

  uint8_t secs = 0;
  if (!readRegs(REG_SECONDS, &secs, 1)) {
    return false;
  }
  g_os_flag = (secs & SECONDS_OS) != 0;
  return true;
}

bool oscillatorStopped() { return g_os_flag; }

bool read(DateTime *out) {
  uint8_t b[7] = {};
  if (!readRegs(REG_SECONDS, b, sizeof(b))) {
    return false;
  }
  g_os_flag = (b[0] & SECONDS_OS) != 0;
  out->second = fromBcd(b[0] & 0x7F);
  out->minute = fromBcd(b[1] & 0x7F);
  out->hour = fromBcd(b[2] & 0x3F);
  out->day = fromBcd(b[3] & 0x3F);
  out->weekday = static_cast<uint8_t>(b[4] & 0x07);
  out->month = fromBcd(b[5] & 0x1F);
  out->year = static_cast<uint16_t>(YEAR_BASE + fromBcd(b[6]));
  return true;
}

bool write(const DateTime &dt) {
  // Writing the seconds register with OS clear is what marks the time valid
  // again; the chip sets OS itself whenever the oscillator has stopped.
  const uint8_t buf[8] = {
      REG_SECONDS,
      static_cast<uint8_t>(toBcd(dt.second) & 0x7F),
      toBcd(dt.minute),
      toBcd(dt.hour),
      toBcd(dt.day),
      static_cast<uint8_t>(dt.weekday & 0x07),
      toBcd(dt.month),
      toBcd(static_cast<uint8_t>(dt.year - YEAR_BASE)),
  };
  if (!i2c_bus::write(board::I2C_ADDR_RTC, buf, sizeof(buf))) {
    return false;
  }
  g_os_flag = false;
  return true;
}

bool readRam(uint8_t *out) { return readRegs(REG_RAM, out, 1); }

bool writeRam(uint8_t value) { return writeReg(REG_RAM, value); }

const char *format(const DateTime &dt, char *buf, size_t len) {
  snprintf(buf, len, "%04u-%02u-%02u %02u:%02u:%02u", dt.year, dt.month, dt.day,
           dt.hour, dt.minute, dt.second);
  return buf;
}

}  // namespace rtc
