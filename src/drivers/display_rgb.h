// ST7262 800x480 RGB565 panel on the ESP32-S3 RGB LCD peripheral.
//
// The panel is dumb: 16 data lines plus DE/HSYNC/VSYNC/PCLK and nothing else.
// There is no control channel, no register set, no init sequence — once the
// peripheral is scanning, whatever is in the framebuffer is on the glass.
// That also means there is no way to ask the panel whether anything is wrong;
// every diagnostic here is inferred from the DMA side.
//
// Two lines this driver needs are not GPIOs: the panel reset is CH422G EXIO3
// and DISP/backlight is EXIO2, so ioexp_ch422g must be up first.
//
// The scarce resource is PSRAM bandwidth, not memory. The framebuffer is
// 768 KB and is read out continuously at ~30 MB/s; the bounce buffers are the
// knob that decides whether that read keeps up. Under this Arduino core PSRAM
// is fixed at 80 MHz (the prebuilt qio_opi libs are built that way), so the
// wiki's 120 MHz recipe is not available to us — bounce size, pixel clock and
// framebuffer count are the only levers.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace display {

struct Config {
  // 16 MHz is the vendor board profile's value for the 800x480 panel. The
  // wiki's 21 MHz belongs to the 1024x600 variant of this board.
  uint32_t pclk_hz;
  // Bounce buffer height in lines. The vendor uses 10. Zero disables bounce
  // buffers entirely, which makes the DMA read PSRAM directly — kept as an
  // option precisely so the difference can be measured rather than assumed.
  size_t bounce_lines;
  // 1 or 2. Two costs another 768 KB of PSRAM and doubles the scanout
  // bandwidth pressure only while switching, but removes tearing on full
  // redraws.
  size_t num_fbs;

  // Vertical front porch in lines; 0 = the board profile's 8. Raised in m27:
  // the prebuilt core has CONFIG_LCD_RGB_RESTART_IN_VSYNC=y (the vendor's
  // IDF build does not), which restarts the DMA at every VSYNC. When that
  // restart lands before the last bounce strip has drained, the panel gets
  // a short frame and shows a band at the bottom whose height scales with
  // the bounce size — persistent while the phase holds, gone when a buffer
  // switch nudges it. More blank lines after the last active one give the
  // drain time before the restart.
  uint16_t vsync_front_porch;

  Config() : pclk_hz(0), bounce_lines(10), num_fbs(1), vsync_front_porch(0) {}
};

bool begin(const Config &cfg = Config());

// The active framebuffer, in PSRAM, h_res * v_res RGB565 pixels. With one
// framebuffer this is live: whatever is written here is on the glass at the
// next scanline, which is exactly why tearing is visible.
uint16_t *framebuffer();
size_t framebufferPixels();

// Copies a rectangle of RGB565 pixels into the framebuffer THROUGH the
// esp_lcd driver, which writes the CPU cache back to PSRAM afterwards.
// A plain memcpy into framebuffer() is not enough: the framebuffer lives
// in PSRAM behind a write-back cache, and the bounce-buffer path
// invalidates the cache before it reads — so lines still dirty in cache
// are exactly what the panel does not see. m27 saw it as a flicker in
// whatever region was written once and never again. x2/y2 inclusive.
bool drawBitmap(int x1, int y1, int x2, int y2, const uint16_t *px);

// Times the writeback in drawBitmap() was refused. Diagnostic.
uint32_t cacheSyncFailures();

// Largest interval between two VSYNC interrupts since the last reset of the
// figure, in microseconds. ~25,600 is a healthy panel; far more means the
// ISR was held off. Diagnostic for the drift the user sees.
uint32_t vsyncGapMaxUs(bool reset);

// Frames in which the bounce refill wrapped — the moment the driver latches
// the framebuffer switch. Compare with vsyncCount(): a frame that did not
// wrap is a frame whose switch never reached the glass.
uint32_t frameBufCompleteCount();

// Double buffering (Config.num_fbs == 2). frameBuffer(i) is the i-th
// PSRAM framebuffer. presentBuffer() makes it the one the panel scans.
// The driver applies the switch at the next frame start itself
// (CONFIG_LCD_RGB_RESTART_IN_VSYNC=y in the prebuilt core); see the .cpp
// for why this function must NOT wait for VSYNC first. The caller is
// responsible for having written the buffer's cache lines back to PSRAM.
uint16_t *frameBuffer(int i);
bool presentBuffer(int i);

// Backlight and panel enable share CH422G EXIO2, so this switches both. Keep
// it off until the framebuffer holds something worth showing: at power-on the
// expander floats EXIO2 high, so the panel is already enabled with garbage
// behind it before any firmware runs.
void setBacklight(bool on);

// Frames actually scanned out, counted in the VSYNC callback. This is the
// panel's refresh rate, not an application frame rate — it should sit at the
// value the timing predicts, and a shortfall means the DMA is starving.
uint32_t vsyncCount();

// There is deliberately no underrun counter here, because the peripheral does
// not provide one. `on_bounce_empty` is a fill hook for the no-framebuffer
// mode, not a starvation signal, and when the DMA does starve it simply clocks
// out stale bytes — the refresh rate does not change. So a starved panel and a
// healthy one are indistinguishable from software: tearing on this board can
// only be judged by eye.

uint32_t configuredPclkHz();
size_t bounceBufferBytes();

// Tears the panel down so a different Config can be tried in the same run.
void end();

}  // namespace display
