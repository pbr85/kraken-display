// GT911 5-point capacitive touch controller.
//
// The controller lives on the touch panel's own FPC, not on the main board —
// the schematic shows only the 8-pin header. It shares the I2C bus with the
// CH422G and the RTC.
//
// Its reset line is CH422G EXIO1, so ioexp_ch422g must be up first. INT is a
// real GPIO (4), and it does double duty: while reset is released the GT911
// samples INT to choose its I2C address, low selecting 0x5D and high 0x14.
// That is why begin() drives INT as an output during the reset and hands it
// back afterwards, and why the reset sequence is not optional even though m12
// showed the controller is never held in reset from cold.
//
// Register access uses a 16-bit big-endian register address and a repeated
// start; the datasheet documents the protocol but its register map was
// removed in Rev.09, so the register semantics here follow Espressif's
// esp_lcd_touch_gt911 (linked in docs/README.md).

#pragma once

#include <stdint.h>

namespace touch {

constexpr uint8_t MAX_POINTS = 5;

struct Point {
  uint8_t id;        // track id, stable while a finger stays down
  uint16_t x;
  uint16_t y;
  uint16_t strength;
};

struct Info {
  char product_id[5];  // "911" plus a terminator
  uint16_t firmware;
  uint16_t x_res;
  uint16_t y_res;
  uint8_t vendor_id;
};

// Runs the reset and address-latch sequence, then reads the controller's
// identity. Fails if the GT911 does not answer afterwards.
bool begin();

const Info &info();

// Returns the number of live points, 0..MAX_POINTS, and fills `out`. Clears
// the controller's status register afterwards, which is required or it stops
// reporting. Returns 0 both for "no touch" and for a failed read; use
// lastReadFailed() to tell them apart.
uint8_t read(Point *out, uint8_t max);
bool lastReadFailed();

// Raw INT level. Active low, driven by the controller once begin() has handed
// the pin back.
bool interruptAsserted();

}  // namespace touch
