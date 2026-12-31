// LVGL 9.5 bound to this board's display and touch drivers.
//
// The render mode is the one decision here that is not a matter of taste, and
// m13 settled it by measurement: the CPU fills the PSRAM framebuffer at
// 28.4 MB/s, so writing all 768,000 bytes takes ~25.8 ms against a 25.6 ms
// frame. Anything that redraws the whole screen every frame therefore spends
// the entire memory budget and leaves nothing for the application.
//
// So this port uses **partial render mode**: LVGL draws into small buffers in
// internal RAM — which is far faster than PSRAM — and the flush callback
// copies only the dirty rectangle into the framebuffer. A typical UI touches a
// small fraction of the screen per frame, which is exactly the shape this
// board can afford.
//
// The alternatives were rejected on the same numbers. FULL mode re-renders
// everything every frame. DIRECT mode draws straight into the framebuffer and
// needs two of them plus area syncing to avoid tearing, and its full-frame
// copies run into the same 25.8 ms wall.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace lvgl_port {

struct Config {
  // Render straight into the panel's two PSRAM framebuffers and switch at
  // VSYNC (LV_DISPLAY_RENDER_MODE_DIRECT). Requires display::Config::num_fbs
  // == 2. This is the vendor's and Espressif's anti-tearing setup for RGB
  // panels; partial mode below writes into the one buffer the panel is
  // scanning, and m27 measured that as tearing on swipes and a flicker
  // wherever LVGL and the bounce copy contended. When true, buffer_lines
  // and buffers_in_psram are ignored.
  bool direct_double;
  // Height of each draw buffer, in lines. Two are allocated, both in internal
  // RAM. 10 lines is 800*10*2 = 16,000 bytes each, 32,000 for the pair.
  //
  // This was 40 until m21 measured what that costs. Internal RAM is the
  // scarce resource once WiFi and TLS run — mbedTLS is compiled
  // INTERNAL_MEM_ALLOC and each TLS session takes ~41 KB — and at 40 lines
  // the pair took 129,032 bytes and left too little for a second concurrent
  // session. Do not raise this without re-running m21: 20 lines already
  // brings the post-handshake margin down to around 28 KB.
  uint16_t buffer_lines;
  // Allocate the draw buffers in PSRAM instead. Slower to render into, but it
  // frees internal RAM — worth having as a lever once WiFi and BLE compete
  // for it.
  bool buffers_in_psram;

  Config() : direct_double(false), buffer_lines(10), buffers_in_psram(false) {}
};

// display and touch must already be up.
bool begin(const Config &cfg = Config());

// Call from the main loop. Returns the milliseconds until LVGL next wants to
// be called, which is what it uses to pace itself.
uint32_t handler();

// Bytes of draw buffer actually allocated, and where they went.
size_t drawBufferBytes();
bool drawBuffersInPsram();

// Frames presented in direct mode (buffer switches), and VSYNC waits that
// timed out — the latter means the panel stopped.
uint32_t presentCount();
uint32_t presentTimeouts();
uint32_t refreshCycles();     // LVGL refresh cycles (REFR_READY events)
void refreshProbe(uint32_t *starts, uint32_t *render_starts, uint32_t *ret_max, bool reset);  // REFR_START, RENDER_START, max wait lv_timer_handler asked for
uint32_t presentsByEvent();   // presents the end-of-cycle hook had to make because flush_is_last never came
uint32_t writebackFailures();  // cache writebacks refused before a present

// Touch path diagnostics: how often LVGL polled the controller, how many of
// those polls saw a finger, and where the last one was. Separates "the
// controller reports nothing" from "LVGL sees presses and does nothing".
void touchStats(uint32_t *reads, uint32_t *pressed, int32_t *x, int32_t *y, bool reset);
uint32_t touchReadMaxUs(bool reset);  // longest single controller read

// Flush callbacks since begin(). In partial mode each one is a dirty-area blit
// into the framebuffer, so this counts real rendering work — unlike counting
// handler() calls, which mostly counts an idle loop spinning.
uint32_t flushCount();

// The most recent flush rectangles, newest last. Diagnostic: when something
// on the glass flickers, this says which area LVGL keeps redrawing, which
// is the question a serial log cannot otherwise answer.
struct FlushArea {
  int16_t x1, y1, x2, y2;
};
constexpr size_t FLUSH_HISTORY = 12;
size_t recentFlushes(FlushArea *out, size_t max);

}  // namespace lvgl_port
