#include "touch_gt911.h"

#include <Arduino.h>

#include "board_pins.h"
#include "i2c_bus.h"
#include "ioexp_ch422g.h"

namespace touch {
namespace {

// Register semantics from Espressif's esp_lcd_touch_gt911; the GT911
// datasheet Rev.09 deleted its register map.
constexpr uint16_t REG_PRODUCT_ID = 0x8140;  // 4 bytes, then fw/res/vendor
constexpr uint16_t REG_STATUS = 0x814E;      // bit7 ready, bits3:0 count
constexpr uint16_t REG_POINTS = 0x814F;      // 8 bytes per point

Info g_info = {};
bool g_read_failed = false;

bool readRegs(uint16_t reg, uint8_t *out, size_t len) {
  const uint8_t addr[2] = {static_cast<uint8_t>(reg >> 8),
                           static_cast<uint8_t>(reg & 0xFF)};
  return i2c_bus::writeRead(board::I2C_ADDR_TOUCH, addr, 2, out, len);
}

bool writeReg(uint16_t reg, uint8_t value) {
  const uint8_t buf[3] = {static_cast<uint8_t>(reg >> 8),
                          static_cast<uint8_t>(reg & 0xFF), value};
  return i2c_bus::write(board::I2C_ADDR_TOUCH, buf, 3);
}

}  // namespace

bool begin() {
  // The address strap: INT must be low at the moment reset is released, or the
  // controller comes up at 0x14 instead and nothing below will find it.
  ch422g::setIoBit(board::EXIO_TOUCH_RST, false);
  delay(20);
  pinMode(board::PIN_TOUCH_INT, OUTPUT);
  digitalWrite(board::PIN_TOUCH_INT, LOW);
  delay(20);
  ch422g::setIoBit(board::EXIO_TOUCH_RST, true);
  // The controller needs this long before it will answer; shortening it makes
  // begin() fail intermittently rather than cleanly.
  delay(200);
  pinMode(board::PIN_TOUCH_INT, INPUT);
  delay(50);

  uint8_t buf[11] = {};
  if (!readRegs(REG_PRODUCT_ID, buf, sizeof(buf))) {
    return false;
  }
  for (int i = 0; i < 4; ++i) {
    g_info.product_id[i] = static_cast<char>(buf[i]);
  }
  g_info.product_id[4] = '\0';
  g_info.firmware = static_cast<uint16_t>(buf[5] << 8 | buf[4]);
  g_info.x_res = static_cast<uint16_t>(buf[7] << 8 | buf[6]);
  g_info.y_res = static_cast<uint16_t>(buf[9] << 8 | buf[8]);
  g_info.vendor_id = buf[10];

  // Leave the status register clear so the first read() is not handed a stale
  // frame from before the reset.
  writeReg(REG_STATUS, 0);
  return true;
}

const Info &info() { return g_info; }

uint8_t read(Point *out, uint8_t max) {
  g_read_failed = false;

  uint8_t status = 0;
  if (!readRegs(REG_STATUS, &status, 1)) {
    g_read_failed = true;
    return 0;
  }
  // Bit 7 is "coordinates ready". Without it the rest of the register is
  // stale, but it still has to be cleared or the controller stops refreshing.
  if ((status & 0x80) == 0) {
    writeReg(REG_STATUS, 0);
    return 0;
  }

  uint8_t count = status & 0x0F;
  if (count > MAX_POINTS) {
    // Not a value the controller should produce; treat it as a bad frame
    // rather than reading a wild length off the bus.
    writeReg(REG_STATUS, 0);
    g_read_failed = true;
    return 0;
  }
  if (count == 0) {
    writeReg(REG_STATUS, 0);
    return 0;
  }

  uint8_t buf[MAX_POINTS * 8] = {};
  if (!readRegs(REG_POINTS, buf, count * 8)) {
    writeReg(REG_STATUS, 0);
    g_read_failed = true;
    return 0;
  }
  // Clearing is mandatory: leave it set and the GT911 never reports again.
  writeReg(REG_STATUS, 0);

  const uint8_t n = count < max ? count : max;
  for (uint8_t i = 0; i < n; ++i) {
    const uint8_t *p = buf + i * 8;
    out[i].id = p[0];
    out[i].x = static_cast<uint16_t>(p[2] << 8 | p[1]);
    out[i].y = static_cast<uint16_t>(p[4] << 8 | p[3]);
    out[i].strength = static_cast<uint16_t>(p[6] << 8 | p[5]);
  }
  return n;
}

bool lastReadFailed() { return g_read_failed; }

bool interruptAsserted() {
  return digitalRead(board::PIN_TOUCH_INT) == LOW;
}

}  // namespace touch
