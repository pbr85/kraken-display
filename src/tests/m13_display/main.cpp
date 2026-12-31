// m13 — RGB panel bring-up, and the bounce-buffer question.
//
// This is the milestone the whole board is shaped around: 768 KB of
// framebuffer in PSRAM, read out continuously at ~30 MB/s, with PSRAM
// bandwidth as the scarce resource.
//
// What can be measured in software:
//   - the achieved VSYNC rate against what the timing predicts, which tells us
//     the peripheral is configured as intended;
//   - how fast the CPU can fill the framebuffer in PSRAM, which is the budget
//     any drawing code has to live inside.
//
// What cannot: whether the picture actually tears. The peripheral has no
// starvation counter, and a starved DMA clocks out stale bytes at exactly the
// same refresh rate as a healthy one. So the sweep at the end runs the same
// animation under three bounce-buffer settings and a human decides.

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_log.h>

#include "board_pins.h"
#include "drivers/display_rgb.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"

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

// Predicted refresh from the timing: total pixel clocks per frame.
float predictedFps(uint32_t pclk_hz) {
  const uint32_t h_total = board::LCD_H_RES + board::LCD_HSYNC_PULSE_WIDTH +
                           board::LCD_HSYNC_BACK_PORCH +
                           board::LCD_HSYNC_FRONT_PORCH;
  const uint32_t v_total = board::LCD_V_RES + board::LCD_VSYNC_PULSE_WIDTH +
                           board::LCD_VSYNC_BACK_PORCH +
                           board::LCD_VSYNC_FRONT_PORCH;
  return static_cast<float>(pclk_hz) / (h_total * v_total);
}

void drawColorBars() {
  uint16_t *fb = display::framebuffer();
  if (fb == nullptr) {
    return;
  }
  // Eight bars, then a horizontal ramp underneath. The ramp is the useful
  // half: banding or wrong ordering in it shows a data-line mix-up that solid
  // bars would hide.
  static const uint16_t bars[8] = {
      rgb565(255, 255, 255), rgb565(255, 255, 0), rgb565(0, 255, 255),
      rgb565(0, 255, 0),     rgb565(255, 0, 255), rgb565(255, 0, 0),
      rgb565(0, 0, 255),     rgb565(0, 0, 0),
  };
  const int split = board::LCD_V_RES * 2 / 3;
  for (int y = 0; y < board::LCD_V_RES; ++y) {
    uint16_t *row = fb + static_cast<size_t>(y) * board::LCD_H_RES;
    if (y < split) {
      for (int x = 0; x < board::LCD_H_RES; ++x) {
        row[x] = bars[(x * 8) / board::LCD_H_RES];
      }
    } else {
      for (int x = 0; x < board::LCD_H_RES; ++x) {
        const uint8_t v = static_cast<uint8_t>((x * 255) / board::LCD_H_RES);
        row[x] = rgb565(v, v, v);
      }
    }
  }
}

// How fast can the CPU fill PSRAM? This is the budget any drawing code has.
void measureFillRate() {
  uint16_t *fb = display::framebuffer();
  if (fb == nullptr) {
    fail("no framebuffer");
    return;
  }
  const size_t px = display::framebufferPixels();
  constexpr int PASSES = 10;
  const uint32_t start = micros();
  for (int i = 0; i < PASSES; ++i) {
    const uint16_t colour = rgb565(i * 25, 0, 255 - i * 25);
    for (size_t p = 0; p < px; ++p) {
      fb[p] = colour;
    }
  }
  const uint32_t elapsed = micros() - start;
  const float mb = (px * 2.0f * PASSES) / (1024.0f * 1024.0f);
  const float secs = elapsed / 1000000.0f;
  Serial.printf("  CPU fill: %.1f MB in %.3f s = %.1f MB/s (%.1f full frames/s)\n",
                mb, secs, mb / secs, PASSES / secs);
}

void measureRefresh(const char *label) {
  const uint32_t before = display::vsyncCount();
  const uint32_t t0 = millis();
  delay(3000);
  const uint32_t frames = display::vsyncCount() - before;
  const uint32_t ms = millis() - t0;
  const float measured = frames * 1000.0f / ms;
  const float predicted = predictedFps(display::configuredPclkHz());
  Serial.printf("  %s: %lu vsync in %lu ms = %.2f Hz (timing predicts %.2f)\n",
                label, static_cast<unsigned long>(frames),
                static_cast<unsigned long>(ms), measured, predicted);
  if (frames == 0) {
    fail("no VSYNC at all — the panel is not scanning");
  } else if (measured < predicted * 0.9f || measured > predicted * 1.1f) {
    fail("refresh rate is not what the timing predicts");
  }
}

// A moving pattern, because tearing is invisible on a static image. The
// vertical bar sweeps once per second and the background scrolls, so a torn
// frame shows as a horizontal break in the bar.
void animate(uint32_t ms, int marker) {
  uint16_t *fb = display::framebuffer();
  if (fb == nullptr) {
    return;
  }
  const uint32_t deadline = millis() + ms;
  uint32_t frame = 0;
  while (millis() < deadline) {
    const int bar = (frame * 24) % board::LCD_H_RES;
    for (int y = 0; y < board::LCD_V_RES; ++y) {
      uint16_t *row = fb + static_cast<size_t>(y) * board::LCD_H_RES;
      const uint8_t shade = static_cast<uint8_t>((y + frame * 4) & 0xFF);
      const uint16_t bg = rgb565(0, shade / 4, shade / 2);
      for (int x = 0; x < board::LCD_H_RES; ++x) {
        row[x] = bg;
      }
      for (int x = bar; x < bar + 40 && x < board::LCD_H_RES; ++x) {
        row[x] = rgb565(255, 255, 255);
      }
      // Red squares along the top edge say which sweep step this is, so a
      // verdict from across the room cannot be pinned on the wrong setting.
      if (y >= 12 && y < 52) {
        for (int i = 0; i < marker; ++i) {
          const int x0 = 12 + i * 52;
          for (int x = x0; x < x0 + 40; ++x) {
            row[x] = rgb565(255, 0, 0);
          }
        }
      }
    }
    ++frame;
  }
}

void trySetting(size_t bounce_lines, uint32_t pclk_hz, int marker) {
  display::end();
  display::Config cfg;
  cfg.bounce_lines = bounce_lines;
  cfg.pclk_hz = pclk_hz;
  cfg.num_fbs = 1;
  Serial.println();
  Serial.printf("-- bounce %u lines, PCLK %lu Hz --\n",
                static_cast<unsigned>(bounce_lines),
                static_cast<unsigned long>(pclk_hz));
  if (!display::begin(cfg)) {
    fail("display::begin() failed for this setting");
    return;
  }
  Serial.printf("  bounce buffers: %u bytes internal, free internal now %u\n",
                static_cast<unsigned>(display::bounceBufferBytes()),
                static_cast<unsigned>(
                    heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
  drawColorBars();
  display::setBacklight(true);
  measureRefresh("refresh");
  Serial.printf("  animating 8 s — WATCH THE SCREEN. Marker: %d red square%s\n",
                marker, marker == 1 ? "" : "s");
  animate(8000, marker);
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m13 RGB display ===");

  if (!i2c_bus::begin() || !ch422g::begin()) {
    fail("expander bring-up failed — display reset and backlight need it");
    return;
  }

  display::Config cfg;  // vendor defaults: 16 MHz, 10 bounce lines, 1 fb
  if (!display::begin(cfg)) {
    fail("display::begin() failed");
    return;
  }
  Serial.printf("panel    : %ux%u RGB565, PCLK %lu Hz\n", board::LCD_H_RES,
                board::LCD_V_RES,
                static_cast<unsigned long>(display::configuredPclkHz()));
  Serial.printf("fb       : %u px (%u KB) in PSRAM, psram free %u\n",
                static_cast<unsigned>(display::framebufferPixels()),
                static_cast<unsigned>(display::framebufferPixels() * 2 / 1024),
                static_cast<unsigned>(
                    heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
  Serial.printf("bounce   : %u bytes of internal RAM\n",
                static_cast<unsigned>(display::bounceBufferBytes()));

  drawColorBars();
  display::setBacklight(true);
  Serial.println();
  Serial.println("-- colour bars up. Expect, left to right: white yellow cyan");
  Serial.println("   green magenta red blue black, over a black-to-white ramp.");
  Serial.println("   Wrong colours or a wrong order means a data-line mix-up.");

  measureRefresh("refresh");
  measureFillRate();

  Serial.println();
  Serial.println("=== bounce-buffer sweep ===");
  Serial.println("Watch each 8 s window and note which are clean.");
  Serial.println("Red squares top-left count the step:");
  Serial.println("1 = 0 lines, 2 = 5, 3 = 10 (vendor), 4 = 20, 5 = 40.");
  Serial.println("Measured verdict: 0 unusable, 5 and 10 clean, 20 bad,");
  Serial.println("30 catastrophic, 40 nearly as bad as 0.");
  // Verdicts recorded on hardware, judged by eye (see SPEC.md). The usable
  // window is narrow and fails on BOTH sides — no buffer starves the DMA, an
  // oversized one is about as bad. Kept as a sweep so it can be re-measured
  // under a real Phase-2 workload, which will stress PSRAM far less than this
  // animation's continuous full-framebuffer rewrite.
  trySetting(0, board::LCD_PCLK_HZ, 1);   // unusable
  trySetting(5, board::LCD_PCLK_HZ, 2);   // clean
  trySetting(10, board::LCD_PCLK_HZ, 3);  // clean — vendor value, the default
  trySetting(20, board::LCD_PCLK_HZ, 4);  // bad
  trySetting(40, board::LCD_PCLK_HZ, 5);  // nearly as bad as none at all

  // Leave the panel in the vendor configuration showing colour bars.
  display::end();
  display::Config final_cfg;
  if (!display::begin(final_cfg)) {
    fail("could not restore the default configuration");
    return;
  }
  drawColorBars();
  display::setBacklight(true);

  Serial.println();
  Serial.println(g_ok ? "RESULT: PASS (tearing needs a human — see the sweep)"
                      : "RESULT: FAIL — see above");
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

void loop() { delay(5000); }
