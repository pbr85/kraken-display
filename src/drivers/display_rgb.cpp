#include "display_rgb.h"

#include <Arduino.h>
#include <esp_attr.h>
#include <esp_cache.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>
#include <esp_heap_caps.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>

#include "board_pins.h"
#include "ioexp_ch422g.h"

namespace display {
namespace {

esp_lcd_panel_handle_t g_panel = nullptr;
uint16_t *g_fb = nullptr;
uint32_t g_msync_fail = 0;
uint16_t *g_fbs[2] = {nullptr, nullptr};
SemaphoreHandle_t g_vsync_sem = nullptr;
volatile int64_t g_vsync_last_us = 0;
volatile uint32_t g_vsync_gap_max_us = 0;
volatile uint32_t g_fb_complete = 0;  // bounce refill wrapped a frame: the moment the fb switch is latched
volatile uint32_t g_vsync = 0;
uint32_t g_pclk_hz = 0;
size_t g_bounce_bytes = 0;

// Runs in ISR context. Keep it to the counter — CONFIG_LCD_RGB_ISR_IRAM_SAFE
// is not set in the prebuilt core, so this need not be in IRAM, but it still
// must not block.
// IRAM: with CONFIG_LCD_RGB_ISR_IRAM_SAFE=y (the HybridCompile build) the
// driver refuses a VSYNC callback that lives in flash — the first hybrid
// run showed "panel vsync 0" and a 0.0 ms gap because registration had
// silently failed. Everything this touches is in DRAM/IRAM.
bool IRAM_ATTR onVsync(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *,
                       void *) {
  // Not ++: incrementing a volatile is deprecated in C++20 and the toolchain
  // warns. The read-modify-write is identical, and the only reader tolerates
  // a torn value because it is a monotonic frame count, not a flag.
  g_vsync = g_vsync + 1;
  // Gap between consecutive VSYNCs. The panel is ~25.6 ms/frame; a much
  // larger gap means this ISR was held off — interrupts disabled or the
  // flash cache off (this handler is not in IRAM in the prebuilt core).
  const int64_t now = esp_timer_get_time();
  if (g_vsync_last_us != 0) {
    const uint32_t gap = static_cast<uint32_t>(now - g_vsync_last_us);
    if (gap > g_vsync_gap_max_us) {
      g_vsync_gap_max_us = gap;
    }
  }
  g_vsync_last_us = now;
  BaseType_t woken = pdFALSE;
  if (g_vsync_sem != nullptr) {
    xSemaphoreGiveFromISR(g_vsync_sem, &woken);
  }
  return woken == pdTRUE;
}

// Fires when the bounce refill wraps at a frame's end — the one moment the
// driver latches cur_fb_index into the index it copies from. If this stops
// advancing while VSYNC keeps coming, presented frames never reach the glass.
bool IRAM_ATTR onFrameBufComplete(esp_lcd_panel_handle_t, const esp_lcd_rgb_panel_event_data_t *, void *) {
  g_fb_complete = g_fb_complete + 1;
  return false;
}

// The panel reset is CH422G EXIO3. The ST7262 has no register interface, so
// this pulse is the only initialisation it gets.
void pulsePanelReset() {
  ch422g::setIoBit(board::EXIO_LCD_RST, false);
  delay(20);
  ch422g::setIoBit(board::EXIO_LCD_RST, true);
  delay(120);
}

}  // namespace

bool begin(const Config &cfg) {
  if (g_panel != nullptr) {
    return true;
  }

  // DISP and the backlight are the same expander bit, and at power-on it
  // floats high — so the panel is already enabled with nothing valid behind
  // it. Force it off before touching anything else.
  ch422g::setIoBit(board::EXIO_DISP, false);
  pulsePanelReset();

  esp_lcd_rgb_panel_config_t panel_cfg = {};
  panel_cfg.clk_src = LCD_CLK_SRC_DEFAULT;
  panel_cfg.timings.pclk_hz =
      cfg.pclk_hz != 0 ? cfg.pclk_hz : board::LCD_PCLK_HZ;
  panel_cfg.timings.h_res = board::LCD_H_RES;
  panel_cfg.timings.v_res = board::LCD_V_RES;
  panel_cfg.timings.hsync_pulse_width = board::LCD_HSYNC_PULSE_WIDTH;
  panel_cfg.timings.hsync_back_porch = board::LCD_HSYNC_BACK_PORCH;
  panel_cfg.timings.hsync_front_porch = board::LCD_HSYNC_FRONT_PORCH;
  panel_cfg.timings.vsync_pulse_width = board::LCD_VSYNC_PULSE_WIDTH;
  panel_cfg.timings.vsync_back_porch = board::LCD_VSYNC_BACK_PORCH;
  panel_cfg.timings.vsync_front_porch =
      cfg.vsync_front_porch != 0 ? cfg.vsync_front_porch : board::LCD_VSYNC_FRONT_PORCH;
  panel_cfg.timings.flags.pclk_active_neg = board::LCD_PCLK_ACTIVE_NEG ? 1 : 0;

  panel_cfg.data_width = 16;
  panel_cfg.in_color_format = LCD_COLOR_FMT_RGB565;
  panel_cfg.out_color_format = LCD_COLOR_FMT_RGB565;
  panel_cfg.num_fbs = cfg.num_fbs == 0 ? 1 : cfg.num_fbs;
  panel_cfg.bounce_buffer_size_px = cfg.bounce_lines * board::LCD_H_RES;
  panel_cfg.dma_burst_size = 64;

  panel_cfg.hsync_gpio_num = static_cast<gpio_num_t>(board::PIN_LCD_HSYNC);
  panel_cfg.vsync_gpio_num = static_cast<gpio_num_t>(board::PIN_LCD_VSYNC);
  panel_cfg.de_gpio_num = static_cast<gpio_num_t>(board::PIN_LCD_DE);
  panel_cfg.pclk_gpio_num = static_cast<gpio_num_t>(board::PIN_LCD_PCLK);
  // Not a GPIO on this board — DISP hangs off the expander.
  panel_cfg.disp_gpio_num = static_cast<gpio_num_t>(board::PIN_LCD_DISP);
  for (int i = 0; i < 16; ++i) {
    panel_cfg.data_gpio_nums[i] = static_cast<gpio_num_t>(board::PIN_LCD_DATA[i]);
  }

  // 768 KB per framebuffer: internal RAM could never hold one.
  panel_cfg.flags.fb_in_psram = 1;
  // Only meaningful with bounce buffers. Frees the cache lines the bounce copy
  // just walked instead of letting a whole framebuffer's worth evict
  // everything else.
#ifdef DISPLAY_NO_BB_INVALIDATE
  // Experiment (m27 flicker): invalidation discards dirty cache lines the
  // CPU has not written back yet. Off, the bounce copy reads through the
  // cache and sees them.
  panel_cfg.flags.bb_invalidate_cache = 0;
#else
  panel_cfg.flags.bb_invalidate_cache = cfg.bounce_lines > 0 ? 1 : 0;
#endif

  if (esp_lcd_new_rgb_panel(&panel_cfg, &g_panel) != ESP_OK) {
    g_panel = nullptr;
    return false;
  }
  if (esp_lcd_panel_reset(g_panel) != ESP_OK ||
      esp_lcd_panel_init(g_panel) != ESP_OK) {
    end();
    return false;
  }

  void *fb = nullptr;
  if (esp_lcd_rgb_panel_get_frame_buffer(g_panel, 1, &fb) != ESP_OK ||
      fb == nullptr) {
    end();
    return false;
  }
  g_fb = static_cast<uint16_t *>(fb);
  g_fbs[0] = g_fb;
  g_fbs[1] = nullptr;
  if (panel_cfg.num_fbs == 2) {
    void *fb0 = nullptr;
    void *fb1 = nullptr;
    if (esp_lcd_rgb_panel_get_frame_buffer(g_panel, 2, &fb0, &fb1) == ESP_OK) {
      g_fbs[0] = static_cast<uint16_t *>(fb0);
      g_fbs[1] = static_cast<uint16_t *>(fb1);
    }
  }
  if (g_vsync_sem == nullptr) {
    g_vsync_sem = xSemaphoreCreateBinary();
  }

  esp_lcd_rgb_panel_event_callbacks_t cbs = {};
  cbs.on_vsync = onVsync;
  // on_bounce_frame_finish is the same union field under its old name; one
  // callback, one counter.
  cbs.on_frame_buf_complete = onFrameBufComplete;
  if (esp_lcd_rgb_panel_register_event_callbacks(g_panel, &cbs, nullptr) != ESP_OK) {
    // Not fatal for the panel, but every VSYNC-based diagnostic is dead.
    Serial.println("  display: VSYNC callback registration FAILED");
  }

  g_vsync = 0;
  g_pclk_hz = panel_cfg.timings.pclk_hz;
  // Two buffers are allocated when bounce is enabled, hence the doubling.
  g_bounce_bytes = panel_cfg.bounce_buffer_size_px * 2 * 2;
  return true;
}

void end() {
  if (g_panel != nullptr) {
    esp_lcd_panel_del(g_panel);
    g_panel = nullptr;
  }
  g_fb = nullptr;
  g_bounce_bytes = 0;
}

uint16_t *framebuffer() { return g_fb; }

bool drawBitmap(int x1, int y1, int x2, int y2, const uint16_t *px) {
  if (g_fb == nullptr) {
    return false;
  }
  // Not esp_lcd_panel_draw_bitmap: on this core that call did more than
  // copy and write back — with it in the flush path the UI task starved
  // (0 fps, touch dead, WiFi association stretched to 20 s). Its source is
  // not in the prebuilt core to read, so the writeback is done here, with
  // the public cache API, and the copy stays a plain memcpy.
  const int32_t w = x2 - x1 + 1;
  const uint16_t *src = px;
  for (int32_t y = y1; y <= y2; ++y) {
    memcpy(g_fb + static_cast<size_t>(y) * board::LCD_H_RES + x1, src,
           static_cast<size_t>(w) * 2);
    src += w;
  }
  // Write the touched rows back to PSRAM in one span. Full rows rather than
  // the exact rectangle: contiguous, one call, and the cache-line
  // alignment the API wants is then only a matter of the UNALIGNED flag.
  uint8_t *start = reinterpret_cast<uint8_t *>(g_fb + static_cast<size_t>(y1) * board::LCD_H_RES);
  const size_t bytes = static_cast<size_t>(y2 - y1 + 1) * board::LCD_H_RES * 2;
  const esp_err_t e = esp_cache_msync(
      start, bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
  if (e != ESP_OK) {
    ++g_msync_fail;
  }
  return e == ESP_OK;
}

uint32_t cacheSyncFailures() { return g_msync_fail; }

uint32_t frameBufCompleteCount() { return g_fb_complete; }

uint32_t vsyncGapMaxUs(bool reset) {
  const uint32_t v = g_vsync_gap_max_us;
  if (reset) {
    g_vsync_gap_max_us = 0;
  }
  return v;
}

uint16_t *frameBuffer(int i) { return (i >= 0 && i < 2) ? g_fbs[i] : nullptr; }

bool presentBuffer(int i) {
  if (g_panel == nullptr || frameBuffer(i) == nullptr) {
    return false;
  }
  // No VSYNC wait here, deliberately. The prebuilt core has
  // CONFIG_LCD_RGB_RESTART_IN_VSYNC=y, so the driver re-primes its bounce
  // buffers and applies the current framebuffer at every frame start on
  // its own. Switching right AFTER a VSYNC — the first version of this
  // function — landed the switch just as the first strips of the new frame
  // had been pre-filled from the old buffer, and the user saw the result:
  // a background-coloured band at the bottom of the panel, as tall as the
  // pre-fill, scaling with the bounce size. Switch now, let the driver
  // take it at the boundary.
  //
  // Passing one of the panel's own framebuffers to draw_bitmap is esp_lcd's
  // documented way to switch which one is scanned; no pixels are copied.
  if (esp_lcd_panel_draw_bitmap(g_panel, 0, 0, board::LCD_H_RES, board::LCD_V_RES,
                                frameBuffer(i)) != ESP_OK) {
    return false;
  }
  // The switch itself is taken by the driver's bounce refill at the next
  // frame start (bb_fb_index = cur_fb_index when bounce_pos_px wraps —
  // esp_lcd_panel_rgb.c). This restart request only sets a flag that the
  // VSYNC handler reads; with CONFIG_LCD_RGB_RESTART_IN_VSYNC=y (the
  // setting this project ended on, after two frozen-display episodes with
  // it off) every frame restarts anyway and the flag is moot. Kept: it is
  // correct in both configurations and documents the intent.
  return esp_lcd_rgb_panel_restart(g_panel) == ESP_OK;
}

size_t framebufferPixels() {
  return static_cast<size_t>(board::LCD_H_RES) * board::LCD_V_RES;
}

void setBacklight(bool on) { ch422g::setIoBit(board::EXIO_DISP, on); }

uint32_t vsyncCount() { return g_vsync; }

uint32_t configuredPclkHz() { return g_pclk_hz; }

size_t bounceBufferBytes() { return g_bounce_bytes; }

}  // namespace display
