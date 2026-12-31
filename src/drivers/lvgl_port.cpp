#include "lvgl_port.h"

#include <Arduino.h>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <lvgl.h>
#include <string.h>

#include "board_pins.h"
#include "display_rgb.h"
#include "touch_gt911.h"

namespace lvgl_port {
namespace {

lv_display_t *g_disp = nullptr;
lv_indev_t *g_indev = nullptr;
uint8_t *g_buf1 = nullptr;
uint8_t *g_buf2 = nullptr;
size_t g_buf_bytes = 0;
bool g_in_psram = false;
uint32_t g_flushes = 0;
bool g_direct = false;
uint32_t g_presents = 0;
uint32_t g_present_timeouts = 0;
uint32_t g_refr_cycles = 0;        // LV_EVENT_REFR_READY count
uint32_t g_refr_starts = 0;        // LV_EVENT_REFR_START count
uint32_t g_render_starts = 0;      // LV_EVENT_RENDER_START count
uint32_t g_handler_ret_max = 0;    // largest 'ms until next timer' lv_timer_handler returned
uint32_t g_presents_by_event = 0;  // presents that the REFR_READY hook had to make
int g_last_flushed_idx = -1;       // framebuffer of the most recent flush this cycle
bool g_presented_this_cycle = false;
uint32_t g_writeback_fail = 0;
uint32_t g_touch_reads = 0;
uint32_t g_touch_pressed = 0;
int32_t g_touch_last_x = -1, g_touch_last_y = -1;
uint32_t g_touch_read_max_us = 0;

// Direct mode bookkeeping. LVGL copies the previous frame's dirty areas
// from the front buffer into the back buffer before rendering the new
// frame's areas into it; both sets are then dirty in the CPU cache and the
// panel must not scan the buffer until they are in PSRAM. Areas are kept
// per frame (rows only — writeback is by full row, contiguous); past
// MAX_AREAS the whole buffer is written back instead.
constexpr size_t MAX_AREAS = 24;
struct Rows {
  int16_t y1, y2;
};
Rows g_cur[MAX_AREAS];
Rows g_prev[MAX_AREAS];
size_t g_cur_n = 0;
size_t g_prev_n = 0;
bool g_cur_overflow = false;
bool g_prev_overflow = false;

void writebackRows(uint8_t *fb, int y1, int y2) {
  uint8_t *start = fb + static_cast<size_t>(y1) * board::LCD_H_RES * 2;
  size_t bytes = static_cast<size_t>(y2 - y1 + 1) * board::LCD_H_RES * 2;
  // In chunks: a cache writeback runs with interrupts held off on this
  // core, and the bounce ISR needs to run every ~0.5 ms. A whole-frame
  // writeback in one call would hold it off for milliseconds.
  constexpr size_t CHUNK = 4 * 1024;  // 4 KB: short enough never to delay a bounce EOF ISR
  while (bytes > 0) {
    const size_t n = bytes < CHUNK ? bytes : CHUNK;
    if (esp_cache_msync(start, n,
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED) != ESP_OK) {
      ++g_writeback_fail;
    }
    start += n;
    bytes -= n;
  }
}

void writebackFrame(uint8_t *fb) {
  if (g_cur_overflow || g_prev_overflow) {
    writebackRows(fb, 0, board::LCD_V_RES - 1);
  } else {
    for (size_t i = 0; i < g_prev_n; ++i) {
      writebackRows(fb, g_prev[i].y1, g_prev[i].y2);
    }
    for (size_t i = 0; i < g_cur_n; ++i) {
      writebackRows(fb, g_cur[i].y1, g_cur[i].y2);
    }
  }
  // This frame's areas become next frame's sync areas.
  memcpy(g_prev, g_cur, sizeof(g_cur));
  g_prev_n = g_cur_n;
  g_prev_overflow = g_cur_overflow;
  g_cur_n = 0;
  g_cur_overflow = false;
}
FlushArea g_hist[FLUSH_HISTORY];
size_t g_hist_n = 0;

// LVGL 9 asks for the tick source through a callback rather than the v8
// LV_TICK_CUSTOM macros.
uint32_t tickCb() { return millis(); }

// Partial mode hands us the dirty rectangle and the pixels for it. The only
// job is to place those rows into the framebuffer; the panel is already
// scanning it out continuously, so there is nothing to trigger afterwards.
void flushCb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
  ++g_flushes;
  g_hist[g_hist_n % FLUSH_HISTORY] = {static_cast<int16_t>(area->x1),
                                      static_cast<int16_t>(area->y1),
                                      static_cast<int16_t>(area->x2),
                                      static_cast<int16_t>(area->y2)};
  ++g_hist_n;
  if (g_direct) {
    // Pixels are already in the framebuffer LVGL rendered into (px_map is
    // that buffer). Nothing to copy; on the last dirty area of the frame,
    // make this buffer the one the panel scans. LVGL then renders the next
    // frame into the other one and keeps the two in sync itself.
    if (g_cur_n < MAX_AREAS) {
      g_cur[g_cur_n++] = {static_cast<int16_t>(area->y1), static_cast<int16_t>(area->y2)};
    } else {
      g_cur_overflow = true;
    }
    if (lv_display_flush_is_last(disp)) {
      // Which framebuffer did LVGL render into? By address RANGE, not by
      // comparing with the buffer's first byte: px_map may point inside the
      // buffer, at the area's first pixel.
      const uint8_t *fb1 = reinterpret_cast<const uint8_t *>(display::frameBuffer(1));
      const int idx = (px_map >= fb1 && px_map < fb1 + g_buf_bytes) ? 1 : 0;
      // Everything this frame put in the back buffer — rendered or synced
      // from the front — must be in PSRAM before the panel scans it.
      // Otherwise the bounce copy's cache invalidation drops those lines,
      // this buffer stays stale there, and the two buffers alternate on
      // every present: a flicker at the rate of the clock, exactly where
      // the last things were drawn.
      writebackFrame(px_map);
      if (display::presentBuffer(idx)) {
        ++g_presents;
      } else {
        ++g_present_timeouts;
      }
      g_presented_this_cycle = true;
    }
    {
      const uint8_t *fb1 = reinterpret_cast<const uint8_t *>(display::frameBuffer(1));
      g_last_flushed_idx = (px_map >= fb1 && px_map < fb1 + g_buf_bytes) ? 1 : 0;
    }
    lv_display_flush_ready(disp);
    return;
  }
  // Partial mode: copy the strip into the live framebuffer, through the
  // driver so its cache lines are written back.
  display::drawBitmap(area->x1, area->y1, area->x2, area->y2,
                      reinterpret_cast<const uint16_t *>(px_map));
  lv_display_flush_ready(disp);
}

// End of a refresh cycle. LVGL promises flush_is_last() on the cycle's final
// flush, and our present hangs on it — but a run showed 12 presents in
// 217 s against ~4 flushes a second: cycles were ending without the flag
// and the panel stayed on the front buffer while LVGL drew into the back.
// This hook is the belt to that brace: if a cycle flushed anything and did
// not present, present the buffer it flushed into. Counted, so the log
// says how often the flag was missing.
void onRefrReady(lv_event_t *) {
  ++g_refr_cycles;
  if (g_direct && !g_presented_this_cycle && g_last_flushed_idx >= 0) {
    writebackFrame(reinterpret_cast<uint8_t *>(display::frameBuffer(g_last_flushed_idx)));
    if (display::presentBuffer(g_last_flushed_idx)) {
      ++g_presents;
      ++g_presents_by_event;
    } else {
      ++g_present_timeouts;
    }
  }
  g_presented_this_cycle = false;
  g_last_flushed_idx = -1;
}

void onRefrStart(lv_event_t *) { ++g_refr_starts; }
void onRenderStart(lv_event_t *) { ++g_render_starts; }

void touchCb(lv_indev_t *, lv_indev_data_t *data) {
  // Coordinates go straight through: m14 established by touching the glass
  // that the touch and display axes agree, with no swap and no mirroring.
  static int32_t last_x = 0;
  static int32_t last_y = 0;
  touch::Point pts[touch::MAX_POINTS];
  const int64_t t0 = esp_timer_get_time();
  const uint8_t n = touch::read(pts, touch::MAX_POINTS);
  const uint32_t took = static_cast<uint32_t>(esp_timer_get_time() - t0);
  if (took > g_touch_read_max_us) {
    g_touch_read_max_us = took;  // an I2C read that runs into a timeout shows here
  }
  ++g_touch_reads;
  if (n > 0) {
    ++g_touch_pressed;
    g_touch_last_x = pts[0].x;
    g_touch_last_y = pts[0].y;
    last_x = pts[0].x;
    last_y = pts[0].y;
    data->state = LV_INDEV_STATE_PRESSED;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
  // LVGL wants the last known position on release too, or the release lands
  // at (0,0) and cancels the press it belongs to.
  data->point.x = last_x;
  data->point.y = last_y;
}

}  // namespace

bool begin(const Config &cfg) {
  if (g_disp != nullptr) {
    return true;
  }
  if (display::framebuffer() == nullptr) {
    return false;
  }

  if (cfg.direct_double) {
    if (display::frameBuffer(1) == nullptr) {
      return false;  // the display was not brought up with num_fbs == 2
    }
    g_direct = true;
    g_buf1 = reinterpret_cast<uint8_t *>(display::frameBuffer(0));
    g_buf2 = reinterpret_cast<uint8_t *>(display::frameBuffer(1));
    g_buf_bytes = static_cast<size_t>(board::LCD_H_RES) * board::LCD_V_RES * 2;
    g_in_psram = true;
    lv_init();
    lv_tick_set_cb(tickCb);
    g_disp = lv_display_create(board::LCD_H_RES, board::LCD_V_RES);
    if (g_disp == nullptr) {
      return false;
    }
    lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(g_disp, flushCb);
    lv_display_set_buffers(g_disp, g_buf1, g_buf2, g_buf_bytes,
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_add_event_cb(g_disp, onRefrReady, LV_EVENT_REFR_READY, nullptr);
    lv_display_add_event_cb(g_disp, onRefrStart, LV_EVENT_REFR_START, nullptr);
    lv_display_add_event_cb(g_disp, onRenderStart, LV_EVENT_RENDER_START, nullptr);
    g_indev = lv_indev_create();
    if (g_indev == nullptr) {
      return false;
    }
    lv_indev_set_type(g_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_indev, touchCb);
    lv_indev_set_display(g_indev, g_disp);
    return true;
  }
  const uint16_t lines = cfg.buffer_lines == 0 ? 10 : cfg.buffer_lines;
  g_buf_bytes = static_cast<size_t>(board::LCD_H_RES) * lines * 2;
  const uint32_t caps =
      cfg.buffers_in_psram ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL;
  g_buf1 = static_cast<uint8_t *>(heap_caps_malloc(g_buf_bytes, caps));
  g_buf2 = static_cast<uint8_t *>(heap_caps_malloc(g_buf_bytes, caps));
  if (g_buf1 == nullptr || g_buf2 == nullptr) {
    heap_caps_free(g_buf1);
    heap_caps_free(g_buf2);
    g_buf1 = g_buf2 = nullptr;
    g_buf_bytes = 0;
    return false;
  }
  g_in_psram = cfg.buffers_in_psram;

  lv_init();
  lv_tick_set_cb(tickCb);

  g_disp = lv_display_create(board::LCD_H_RES, board::LCD_V_RES);
  if (g_disp == nullptr) {
    return false;
  }
  lv_display_set_color_format(g_disp, LV_COLOR_FORMAT_RGB565);
  lv_display_set_flush_cb(g_disp, flushCb);
  lv_display_set_buffers(g_disp, g_buf1, g_buf2, g_buf_bytes,
                         LV_DISPLAY_RENDER_MODE_PARTIAL);

  g_indev = lv_indev_create();
  if (g_indev == nullptr) {
    return false;
  }
  lv_indev_set_type(g_indev, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(g_indev, touchCb);
  lv_indev_set_display(g_indev, g_disp);
  return true;
}

uint32_t handler() {
  const uint32_t r = lv_timer_handler();
  if (r != LV_NO_TIMER_READY && r > g_handler_ret_max) {
    g_handler_ret_max = r;
  }
  return r;
}

size_t drawBufferBytes() { return g_buf_bytes; }

bool drawBuffersInPsram() { return g_in_psram; }

uint32_t flushCount() { return g_flushes; }
uint32_t presentCount() { return g_presents; }
uint32_t presentTimeouts() { return g_present_timeouts; }
uint32_t refreshCycles() { return g_refr_cycles; }
void refreshProbe(uint32_t *starts, uint32_t *render_starts, uint32_t *ret_max, bool reset) {
  *starts = g_refr_starts; *render_starts = g_render_starts; *ret_max = g_handler_ret_max;
  if (reset) { g_handler_ret_max = 0; }
}
uint32_t presentsByEvent() { return g_presents_by_event; }
uint32_t writebackFailures() { return g_writeback_fail; }

void touchStats(uint32_t *reads, uint32_t *pressed, int32_t *x, int32_t *y, bool reset) {
  *reads = g_touch_reads;
  *pressed = g_touch_pressed;
  *x = g_touch_last_x;
  *y = g_touch_last_y;
  if (reset) {
    g_touch_reads = 0;
    g_touch_pressed = 0;
  }
}

uint32_t touchReadMaxUs(bool reset) {
  const uint32_t v = g_touch_read_max_us;
  if (reset) {
    g_touch_read_max_us = 0;
  }
  return v;
}

size_t recentFlushes(FlushArea *out, size_t max) {
  const size_t have = g_hist_n < FLUSH_HISTORY ? g_hist_n : FLUSH_HISTORY;
  const size_t n = have < max ? have : max;
  for (size_t i = 0; i < n; ++i) {
    out[i] = g_hist[(g_hist_n - n + i) % FLUSH_HISTORY];
  }
  return n;
}

}  // namespace lvgl_port
