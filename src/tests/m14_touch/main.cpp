// m14 — GT911 touch bring-up.
//
// The reset and address-latch sequence was already proven in m11/m12, so the
// interesting question here is the coordinate mapping. The vendor board
// profile sets SWAP_XY, MIRROR_X and MIRROR_Y all to 0, but that is a claim
// about how the touch panel is bonded to the glass, and the only way to check
// it is to touch a known corner and see what comes back.
//
// So the test is guided: it lights one corner at a time and records where the
// controller says the finger was. Four touches settle orientation and
// mirroring outright, instead of inferring them from a config header.
//
// Afterwards it free-draws under the finger, which is both the demo and the
// check that tracking is sane across the whole surface.

#include <Arduino.h>
#include <esp_log.h>

#include "board_pins.h"
#include "drivers/display_rgb.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/touch_gt911.h"

namespace {

bool g_ok = true;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return static_cast<uint16_t>(((r & 0xF8) << 8) | ((g & 0xFC) << 3) |
                               (b >> 3));
}

void fillRect(int x, int y, int w, int h, uint16_t colour) {
  uint16_t *fb = display::framebuffer();
  if (fb == nullptr) {
    return;
  }
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > board::LCD_H_RES) w = board::LCD_H_RES - x;
  if (y + h > board::LCD_V_RES) h = board::LCD_V_RES - y;
  for (int row = y; row < y + h; ++row) {
    uint16_t *p = fb + static_cast<size_t>(row) * board::LCD_H_RES + x;
    for (int col = 0; col < w; ++col) {
      p[col] = colour;
    }
  }
}

void clearScreen(uint16_t colour) {
  fillRect(0, 0, board::LCD_H_RES, board::LCD_V_RES, colour);
}

struct CornerResult {
  const char *name;
  int target_x;
  int target_y;
  bool got;
  uint16_t x;
  uint16_t y;
};

constexpr int BOX = 140;

// target_x/target_y are the CENTRE of the box the finger aims at, not the
// extreme corner pixel. Comparing against 0 and 799 would make an accurate
// panel look like it under-reports its range by the box half-width, which is
// exactly the wrong conclusion to draw.
CornerResult g_corners[4] = {
    {"top-left", BOX / 2, BOX / 2, false, 0, 0},
    {"top-right", board::LCD_H_RES - 1 - BOX / 2, BOX / 2, false, 0, 0},
    {"bottom-right", board::LCD_H_RES - 1 - BOX / 2,
     board::LCD_V_RES - 1 - BOX / 2, false, 0, 0},
    {"bottom-left", BOX / 2, board::LCD_V_RES - 1 - BOX / 2, false, 0, 0},
};

// Waits for a finger and returns its position once a few consecutive reads
// agree, so a single noisy frame cannot define a corner.
bool waitForTouch(uint16_t *x, uint16_t *y, uint32_t timeout_ms) {
  const uint32_t deadline = millis() + timeout_ms;
  touch::Point pts[touch::MAX_POINTS];
  int stable = 0;
  uint32_t sx = 0, sy = 0;
  while (millis() < deadline) {
    const uint8_t n = touch::read(pts, touch::MAX_POINTS);
    if (n > 0) {
      sx += pts[0].x;
      sy += pts[0].y;
      if (++stable >= 4) {
        *x = static_cast<uint16_t>(sx / stable);
        *y = static_cast<uint16_t>(sy / stable);
        return true;
      }
    } else {
      stable = 0;
      sx = sy = 0;
    }
    delay(15);
  }
  return false;
}

void waitForRelease() {
  touch::Point pts[touch::MAX_POINTS];
  const uint32_t deadline = millis() + 5000;
  while (millis() < deadline) {
    if (touch::read(pts, touch::MAX_POINTS) == 0) {
      return;
    }
    delay(20);
  }
}

void runCornerTest() {
  for (int i = 0; i < 4; ++i) {
    CornerResult &c = g_corners[i];
    clearScreen(rgb565(0, 0, 40));
    const int bx = c.target_x - BOX / 2;
    const int by = c.target_y - BOX / 2;
    fillRect(bx, by, BOX, BOX, rgb565(255, 255, 255));
    // A dark bullseye, so the finger has something precise to aim at and the
    // deviation figure means something.
    fillRect(c.target_x - 6, c.target_y - 6, 12, 12, rgb565(0, 0, 0));
    Serial.printf("  touch the WHITE corner: %s\n", c.name);

    uint16_t x = 0, y = 0;
    if (waitForTouch(&x, &y, 20000)) {
      c.got = true;
      c.x = x;
      c.y = y;
      Serial.printf("    got x=%u y=%u\n", x, y);
      // Acknowledge in green so it is obvious the touch registered.
      fillRect(bx, by, BOX, BOX, rgb565(0, 220, 0));
      waitForRelease();
      delay(300);
    } else {
      Serial.printf("    timed out — no touch\n");
    }
  }
}

void reportMapping() {
  Serial.println();
  Serial.println("-- coordinate mapping --");
  for (int i = 0; i < 4; ++i) {
    const CornerResult &c = g_corners[i];
    if (c.got) {
      Serial.printf("  %-13s aim (%3d,%3d) -> reported (%4u,%4u)  off by "
                    "(%+d,%+d)\n",
                    c.name, c.target_x, c.target_y, c.x, c.y,
                    static_cast<int>(c.x) - c.target_x,
                    static_cast<int>(c.y) - c.target_y);
    } else {
      Serial.printf("  %-13s NOT CAPTURED\n", c.name);
    }
  }

  const CornerResult &tl = g_corners[0];
  const CornerResult &tr = g_corners[1];
  const CornerResult &br = g_corners[2];
  const CornerResult &bl = g_corners[3];
  if (!tl.got || !tr.got || !br.got || !bl.got) {
    fail("not all corners were captured — mapping undetermined");
    return;
  }

  // Going left to right along the top edge, which reported axis moved?
  const int dx_horizontal = static_cast<int>(tr.x) - static_cast<int>(tl.x);
  const int dy_horizontal = static_cast<int>(tr.y) - static_cast<int>(tl.y);
  // Going top to bottom down the left edge, likewise.
  const int dx_vertical = static_cast<int>(bl.x) - static_cast<int>(tl.x);
  const int dy_vertical = static_cast<int>(bl.y) - static_cast<int>(tl.y);

  const bool swapped = abs(dx_horizontal) < abs(dy_horizontal);
  Serial.printf("  moving right along the top edge: dx=%+d dy=%+d\n",
                dx_horizontal, dy_horizontal);
  Serial.printf("  moving down the left edge      : dx=%+d dy=%+d\n",
                dx_vertical, dy_vertical);

  if (swapped) {
    Serial.println("  => axes are SWAPPED relative to the display");
    fail("touch axes do not match the display — board_pins/SPEC need updating");
    return;
  }
  const bool mirror_x = dx_horizontal < 0;
  const bool mirror_y = dy_vertical < 0;
  Serial.printf("  => swap_xy=0 mirror_x=%d mirror_y=%d\n", mirror_x ? 1 : 0,
                mirror_y ? 1 : 0);
  if (mirror_x || mirror_y) {
    fail("touch is mirrored relative to the display — needs a transform");
  } else {
    Serial.println("  => touch and display axes agree, no transform needed");
  }

  // Deviation from the aim points is the honest accuracy figure. It bundles
  // in however well the finger hit the bullseye, so it is an upper bound on
  // the controller's error, not a measurement of it.
  int worst = 0;
  for (int i = 0; i < 4; ++i) {
    const int ex = abs(static_cast<int>(g_corners[i].x) - g_corners[i].target_x);
    const int ey = abs(static_cast<int>(g_corners[i].y) - g_corners[i].target_y);
    if (ex > worst) worst = ex;
    if (ey > worst) worst = ey;
  }
  Serial.printf("  worst deviation from aim point: %d px (includes human aim)\n",
                worst);
}

void freeDraw(uint32_t ms) {
  static const uint16_t palette[touch::MAX_POINTS] = {
      rgb565(255, 80, 80),  rgb565(80, 255, 80),  rgb565(80, 160, 255),
      rgb565(255, 255, 80), rgb565(255, 80, 255),
  };
  touch::Point pts[touch::MAX_POINTS];
  const uint32_t deadline = millis() + ms;
  while (millis() < deadline) {
    const uint8_t n = touch::read(pts, touch::MAX_POINTS);
    for (uint8_t i = 0; i < n; ++i) {
      const int x = pts[i].x;
      const int y = pts[i].y;
      if (x < board::LCD_H_RES && y < board::LCD_V_RES) {
        fillRect(x - 8, y - 8, 16, 16, palette[pts[i].id % touch::MAX_POINTS]);
      }
    }
    delay(10);
  }
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m14 GT911 touch ===");

  if (!i2c_bus::begin() || !ch422g::begin()) {
    fail("expander bring-up failed");
    return;
  }
  display::Config cfg;
  if (!display::begin(cfg)) {
    fail("display::begin() failed");
    return;
  }
  clearScreen(rgb565(0, 0, 40));
  display::setBacklight(true);

  if (!touch::begin()) {
    fail("touch::begin() failed — the GT911 did not answer after reset");
    return;
  }
  const touch::Info &i = touch::info();
  Serial.printf("product  : \"%s\"  firmware 0x%04x  vendor 0x%02x\n",
                i.product_id, i.firmware, i.vendor_id);
  Serial.printf("reported resolution: %ux%u (panel is %ux%u)\n", i.x_res,
                i.y_res, board::LCD_H_RES, board::LCD_V_RES);
  Serial.printf("INT line : %s\n",
                touch::interruptAsserted() ? "asserted" : "idle");

  if (i.product_id[0] != '9' || i.product_id[1] != '1' ||
      i.product_id[2] != '1') {
    fail("product ID is not 911 — this is not the controller we assumed");
  }
  if (i.x_res != board::LCD_H_RES || i.y_res != board::LCD_V_RES) {
    // Not fatal: the controller's stored config can disagree with the panel
    // and still report usable coordinates. Worth knowing, not worth failing.
    Serial.println("  note: the controller's configured resolution does not "
                   "match the panel; coordinates may need scaling");
  }

  Serial.println();
  Serial.println("-- corner test: touch each white corner as it appears --");
  runCornerTest();
  reportMapping();

  clearScreen(rgb565(0, 0, 40));
  Serial.println();
  Serial.println("-- free draw: drag a finger, up to 5 at once --");
  freeDraw(30000);

  Serial.println();
  Serial.println(g_ok ? "RESULT: PASS" : "RESULT: FAIL — see above");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  delay(200);
  esp_log_level_set("*", ESP_LOG_NONE);
  run();
}

void loop() {
  // The corner test needs a person, and the first pass almost certainly ran
  // before anyone was at the panel. So keep offering the corners until all
  // four are captured, then settle into free draw. Nothing here depends on
  // catching the right boot.
  bool complete = true;
  for (int i = 0; i < 4; ++i) {
    if (!g_corners[i].got) {
      complete = false;
    }
  }
  if (!complete) {
    Serial.println();
    Serial.println("-- corner test (retry): touch each white corner --");
    runCornerTest();
    reportMapping();
    return;
  }
  freeDraw(10000);
  reportMapping();
}
