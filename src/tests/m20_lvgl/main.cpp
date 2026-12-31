// m20 — LVGL 9.5 on this board.
//
// Two things to establish, in order:
//
//  1. That the stack works end to end: LVGL renders, the flush lands on the
//     glass, and touch drives real widgets.
//  2. What it costs. The wiki claims 26 fps for the LVGL benchmark on a single
//     core, measured under ESP-IDF with LVGL 8.4 at 21 MHz PCLK — a different
//     LVGL, a different framework and the 1024x600 panel's pixel clock. It is
//     a number to compare against, not one to inherit, so LVGL's own benchmark
//     is built in and can be run instead of the demo UI: build the
//     m20_lvgl_bench environment, which defines M20_BENCHMARK.
//
// Note what the frame counter counts. Calls to lv_timer_handler() are not
// frames — an idle UI spins through hundreds of them a second having rendered
// nothing. The figure reported here is flush callbacks, each of which is a
// real dirty-area blit into the framebuffer.
//
// The render mode was decided by the m13 measurement, not by preference — see
// drivers/lvgl_port.h.

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>

#include "board_pins.h"
#include "drivers/display_rgb.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/lvgl_port.h"
#include "drivers/touch_gt911.h"

#if LV_USE_DEMO_BENCHMARK
#include <demos/benchmark/lv_demo_benchmark.h>
#endif
#if LV_USE_DEMO_WIDGETS
#include <demos/widgets/lv_demo_widgets.h>
#endif

namespace {

bool g_ok = true;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

lv_obj_t *g_fps_label = nullptr;
lv_obj_t *g_touch_label = nullptr;

#ifdef M20_BENCHMARK
void benchmarkDone(const lv_demo_benchmark_summary_t *s) {
  Serial.println();
  Serial.println("=== LVGL benchmark summary ===");
  if (s == nullptr || s->valid_scene_cnt < 1) {
    Serial.println("  no valid scenes — the benchmark did not produce a result");
    return;
  }
  Serial.printf("  scenes measured    : %ld\n",
                static_cast<long>(s->valid_scene_cnt));
  Serial.printf("  average FPS        : %ld\n",
                static_cast<long>(s->total_avg_fps / s->valid_scene_cnt));
  Serial.printf("  average CPU load   : %ld %%\n",
                static_cast<long>(s->total_avg_cpu / s->valid_scene_cnt));
  Serial.printf("  average render time: %ld ms\n",
                static_cast<long>(s->total_avg_render_time / s->valid_scene_cnt));
  Serial.printf("  average flush time : %ld ms\n",
                static_cast<long>(s->total_avg_flush_time / s->valid_scene_cnt));
  Serial.println("  (the wiki's 26 fps was LVGL 8.4 under ESP-IDF at 21 MHz");
  Serial.println("   PCLK on the 1024x600 panel — related, not comparable)");
}
#endif

void reportHeap(const char *when) {
  Serial.printf("  heap %-14s internal %u free (largest %u), psram %u free\n",
                when,
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(
                    heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}

// A small UI that exercises the parts a real product would: a button that
// changes state, a slider that redraws a wide area, and live text.
void buildUi() {
  lv_obj_t *scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x101828), LV_PART_MAIN);

  lv_obj_t *title = lv_label_create(scr);
  lv_label_set_text(title, "waveshare_touch43b - m20 LVGL 9.5");
  lv_obj_set_style_text_color(title, lv_color_hex(0xE6EDF3), LV_PART_MAIN);
  lv_obj_set_style_text_font(title, &lv_font_montserrat_28, LV_PART_MAIN);
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

  g_fps_label = lv_label_create(scr);
  lv_obj_set_style_text_color(g_fps_label, lv_color_hex(0x9FB3C8), LV_PART_MAIN);
  lv_obj_set_style_text_font(g_fps_label, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_label_set_text(g_fps_label, "measuring...");
  lv_obj_align(g_fps_label, LV_ALIGN_TOP_MID, 0, 76);

  g_touch_label = lv_label_create(scr);
  lv_obj_set_style_text_color(g_touch_label, lv_color_hex(0x9FB3C8),
                              LV_PART_MAIN);
  lv_obj_set_style_text_font(g_touch_label, &lv_font_montserrat_20,
                             LV_PART_MAIN);
  lv_label_set_text(g_touch_label, "touch: -");
  lv_obj_align(g_touch_label, LV_ALIGN_TOP_MID, 0, 110);

  // Explicit positions rather than centre-relative offsets: the first attempt
  // aligned all three to the centre and the button and arc overlapped around
  // x 320-360. Laid out left to right across the 800 px width with gaps.
  lv_obj_t *btn = lv_button_create(scr);
  lv_obj_set_size(btn, 220, 90);
  lv_obj_set_pos(btn, 60, 230);
  lv_obj_add_flag(btn, LV_OBJ_FLAG_CHECKABLE);
  lv_obj_t *btn_label = lv_label_create(btn);
  lv_label_set_text(btn_label, "Toggle me");
  lv_obj_set_style_text_font(btn_label, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_center(btn_label);

  lv_obj_t *slider = lv_slider_create(scr);
  lv_obj_set_width(slider, 260);
  lv_obj_set_pos(slider, 330, 265);

  lv_obj_t *arc = lv_arc_create(scr);
  lv_obj_set_size(arc, 150, 150);
  lv_obj_set_pos(arc, 620, 200);
  lv_arc_set_value(arc, 60);
}

void updateLabels(float flushes_per_s) {
  if (g_fps_label != nullptr) {
    lv_label_set_text_fmt(g_fps_label, "%d flushes/s  |  panel 39 Hz",
                          static_cast<int>(flushes_per_s));
  }
  if (g_touch_label != nullptr) {
    touch::Point p[touch::MAX_POINTS];
    const uint8_t n = touch::read(p, touch::MAX_POINTS);
    if (n > 0) {
      lv_label_set_text_fmt(g_touch_label, "touch: %u point(s), first %u,%u", n,
                            p[0].x, p[0].y);
    }
  }
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m20 LVGL 9.5 ===");
  Serial.printf("lvgl     : %d.%d.%d\n", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR,
                LVGL_VERSION_PATCH);

  if (!i2c_bus::begin() || !ch422g::begin()) {
    fail("expander bring-up failed");
    return;
  }
  reportHeap("before display");
  display::Config dcfg;  // 16 MHz, 10 bounce lines — the m13 optimum
  if (!display::begin(dcfg)) {
    fail("display::begin() failed");
    return;
  }
  if (!touch::begin()) {
    fail("touch::begin() failed");
    return;
  }
  reportHeap("after drivers");

  lvgl_port::Config lcfg;
  if (!lvgl_port::begin(lcfg)) {
    fail("lvgl_port::begin() failed — most likely the draw buffers did not fit");
    return;
  }
  Serial.printf("  draw buffers : 2 x %u bytes in %s\n",
                static_cast<unsigned>(lvgl_port::drawBufferBytes()),
                lvgl_port::drawBuffersInPsram() ? "PSRAM" : "internal RAM");
  reportHeap("after lvgl");

#ifdef M20_BENCHMARK
  Serial.println();
  Serial.println("  running LVGL's own benchmark. It draws a summary table on");
  Serial.println("  the panel; the end callback repeats it on serial so the");
  Serial.println("  numbers land in the log rather than only on the glass.");
  lv_demo_benchmark_set_end_cb(benchmarkDone);
  lv_demo_benchmark();
#else
  buildUi();
  Serial.println();
  Serial.println("  UI is up. Touch the button, drag the slider and the arc.");
#endif
  display::setBacklight(true);
}

}  // namespace

void setup() {
  Serial.begin(115200);
  // Never block on the USB-CDC. The default 100 ms TX timeout applies to
  // every write while a host is "connected" (DTR held) but not reading — a
  // serial monitor opened and closed without dropping DTR leaves exactly
  // that state — and the 10 s report then stalled the loop for ~9 s of
  // every 10: the clock "ticked every ten seconds". Found 2026-09-06 after
  // a day of chasing it in the display path; SPEC, m27/m28.
  Serial.setTxTimeoutMs(0);
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  delay(200);
  esp_log_level_set("*", ESP_LOG_NONE);
  run();
}

void loop() {
  static uint32_t window_start = 0;
  static uint32_t window_flushes = 0;
  static uint32_t window_passes = 0;
  static uint32_t last_report = 0;

  if (!g_ok) {
    delay(5000);
    return;
  }

  lvgl_port::handler();
  ++window_passes;

  const uint32_t now = millis();
  if (window_start == 0) {
    window_start = now;
    window_flushes = lvgl_port::flushCount();
  }
  if (now - window_start >= 1000) {
    // Both rates come from the same window, so they are comparable.
    const uint32_t elapsed = now - window_start;
    const uint32_t flushes = lvgl_port::flushCount() - window_flushes;
    const float flush_per_s = flushes * 1000.0f / elapsed;
    const float pass_per_s = window_passes * 1000.0f / elapsed;
    updateLabels(flush_per_s);
    window_flushes = lvgl_port::flushCount();
    window_passes = 0;
    window_start = now;
    // Print rarely; the point is a stable figure, not a stream.
    if (now - last_report >= 10000) {
      last_report = now;
      Serial.printf("  %.1f flushes/s, %.0f handler passes/s, internal heap "
                    "%u free\n",
                    flush_per_s, pass_per_s,
                    static_cast<unsigned>(
                        heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
    }
  }
  delay(2);
}
