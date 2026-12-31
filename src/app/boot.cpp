#include "boot.h"

#include <lvgl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace boot {
namespace {

lv_obj_t *g_scr = nullptr;
lv_obj_t *g_chart = nullptr;
lv_chart_series_t *g_series = nullptr;
lv_obj_t *g_dot[static_cast<int>(Stage::Count)] = {};
lv_obj_t *g_text[static_cast<int>(Stage::Count)] = {};
lv_obj_t *g_bar = nullptr;
lv_obj_t *g_detail = nullptr;
int g_done = 0;
// A stage can fail and later succeed (the network retry), so the bar counts
// stages, not reports.
bool g_counted[static_cast<int>(Stage::Count)] = {};

constexpr int POINTS = 96;
int32_t g_curve[POINTS];
int32_t g_shown[POINTS];  // g_curve revealed left to right; the rest LV_CHART_POINT_NONE

const char *const NAMES[] = {"settings", "display", "wifi", "time", "history", "market", "account"};

// A calm synthetic price walk, deterministic, so the boot always looks the
// same: two sines and a gentle drift.
void makeCurve() {
  for (int i = 0; i < POINTS; ++i) {
    const float x = static_cast<float>(i) / POINTS;
    const float v = 50.0f + 18.0f * x + 12.0f * sinf(x * 9.4f) + 6.0f * sinf(x * 23.1f + 1.3f) + 3.0f * sinf(x * 51.0f);
    g_curve[i] = static_cast<int32_t>(v * 10.0f);
  }
}

// The animation: reveal one more point each step. Points not yet revealed
// are LV_CHART_POINT_NONE, which the chart simply does not draw — cheaper and
// safer than changing the point count under an external array.
void revealCb(void *, int32_t v) {
  if (g_chart == nullptr) {
    return;
  }
  const int n = v < 0 ? 0 : (v > POINTS ? POINTS : v);
  for (int i = 0; i < POINTS; ++i) {
    g_shown[i] = i < n ? g_curve[i] : LV_CHART_POINT_NONE;
  }
  lv_chart_refresh(g_chart);
}

}  // namespace

void begin(const char *build) {
  makeCurve();
  g_scr = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(g_scr, lv_color_hex(0x0B1220), LV_PART_MAIN);
  lv_obj_set_style_bg_grad_color(g_scr, lv_color_hex(0x101828), LV_PART_MAIN);
  lv_obj_set_style_bg_grad_dir(g_scr, LV_GRAD_DIR_VER, LV_PART_MAIN);
  lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *title = lv_label_create(g_scr);
  lv_obj_set_style_text_font(title, &lv_font_montserrat_28, LV_PART_MAIN);
  lv_obj_set_style_text_color(title, lv_color_hex(0xE6EDF3), LV_PART_MAIN);
  lv_label_set_text(title, "waveshare_touch43b");
  lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 26);

  lv_obj_t *tag = lv_label_create(g_scr);
  lv_obj_set_style_text_font(tag, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(tag, lv_color_hex(0x9FB3C8), LV_PART_MAIN);
  char t[64];
  snprintf(t, sizeof(t), "Kraken display   .   build %s", build ? build : "?");
  lv_label_set_text(tag, t);
  lv_obj_align(tag, LV_ALIGN_TOP_MID, 0, 64);

  // The line that draws itself.
  g_chart = lv_chart_create(g_scr);
  lv_obj_set_size(g_chart, 640, 170);
  lv_obj_align(g_chart, LV_ALIGN_TOP_MID, 0, 104);
  lv_chart_set_type(g_chart, LV_CHART_TYPE_LINE);
  lv_chart_set_div_line_count(g_chart, 0, 0);
  lv_obj_set_style_bg_opa(g_chart, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_border_width(g_chart, 0, LV_PART_MAIN);
  lv_obj_set_style_size(g_chart, 0, 0, LV_PART_INDICATOR);
  lv_obj_set_style_line_width(g_chart, 4, LV_PART_ITEMS);
  lv_obj_set_style_line_rounded(g_chart, true, LV_PART_ITEMS);
  lv_chart_set_range(g_chart, LV_CHART_AXIS_PRIMARY_Y, 300, 950);
  g_series = lv_chart_add_series(g_chart, lv_color_hex(0x4CC9F0), LV_CHART_AXIS_PRIMARY_Y);
  for (int i = 0; i < POINTS; ++i) {
    g_shown[i] = LV_CHART_POINT_NONE;
  }
  lv_chart_set_point_count(g_chart, POINTS);
  lv_chart_set_ext_y_array(g_chart, g_series, g_shown);

  lv_anim_t a;
  lv_anim_init(&a);
  lv_anim_set_var(&a, g_chart);
  lv_anim_set_exec_cb(&a, revealCb);
  lv_anim_set_values(&a, 0, POINTS);
  lv_anim_set_duration(&a, 1600);
  lv_anim_set_delay(&a, 150);
  lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
  lv_anim_start(&a);

  // Stages: dot + name, in one row.
  const int n = static_cast<int>(Stage::Count);
  const int cell = 800 / n;
  for (int i = 0; i < n; ++i) {
    lv_obj_t *d = lv_obj_create(g_scr);
    lv_obj_set_size(d, 14, 14);
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_border_width(d, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(d, lv_color_hex(0x3A4A66), LV_PART_MAIN);
    lv_obj_remove_flag(d, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(d, i * cell + cell / 2 - 7, 300);
    g_dot[i] = d;
    lv_obj_t *l = lv_label_create(g_scr);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(0x9FB3C8), LV_PART_MAIN);
    lv_obj_set_width(l, cell);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_label_set_text(l, NAMES[i]);
    lv_obj_set_pos(l, i * cell, 322);
    g_text[i] = l;
  }

  g_detail = lv_label_create(g_scr);
  lv_obj_set_style_text_font(g_detail, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_detail, lv_color_hex(0xE6EDF3), LV_PART_MAIN);
  lv_obj_set_width(g_detail, 760);
  lv_obj_set_style_text_align(g_detail, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  lv_label_set_long_mode(g_detail, LV_LABEL_LONG_CLIP);
  lv_label_set_text(g_detail, "");
  lv_obj_align(g_detail, LV_ALIGN_TOP_MID, 0, 366);

  g_bar = lv_bar_create(g_scr);
  lv_obj_set_size(g_bar, 640, 8);
  lv_obj_align(g_bar, LV_ALIGN_BOTTOM_MID, 0, -36);
  lv_bar_set_range(g_bar, 0, n);
  lv_bar_set_value(g_bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(g_bar, lv_color_hex(0x1F2A44), LV_PART_MAIN);
  lv_obj_set_style_bg_color(g_bar, lv_color_hex(0x4CC9F0), LV_PART_INDICATOR);
  lv_obj_set_style_anim_duration(g_bar, 300, LV_PART_MAIN);

  lv_screen_load(g_scr);
}

void stage(Stage s, State st, const char *detail) {
  if (g_scr == nullptr) {
    return;
  }
  const int i = static_cast<int>(s);
  uint32_t col = 0x3A4A66;
  switch (st) {
    case State::Running: col = 0x4CC9F0; break;
    case State::Ok: col = 0x3DD58A; break;
    case State::Failed: col = 0xF25F5C; break;
    case State::Skipped: col = 0x9FB3C8; break;
    default: break;
  }
  lv_obj_set_style_bg_color(g_dot[i], lv_color_hex(col), LV_PART_MAIN);
  if (detail != nullptr) {
    char line[96];
    snprintf(line, sizeof(line), "%s: %s", NAMES[i], detail);
    lv_label_set_text(g_detail, line);
    lv_obj_set_style_text_color(g_detail, lv_color_hex(st == State::Failed ? 0xF25F5C : 0xE6EDF3), LV_PART_MAIN);
  }
  if ((st == State::Ok || st == State::Failed || st == State::Skipped) && !g_counted[i]) {
    g_counted[i] = true;
    ++g_done;
    lv_bar_set_value(g_bar, g_done, LV_ANIM_ON);
  }
}

void finish(void *ui_screen) {
  if (g_scr == nullptr) {
    return;
  }
  lv_anim_delete(g_chart, nullptr);
  // Fade over, and auto-delete the boot screen once it is no longer shown.
  lv_screen_load_anim(static_cast<lv_obj_t *>(ui_screen), LV_SCR_LOAD_ANIM_FADE_IN, 450, 0, true);
  g_scr = nullptr;
  g_chart = nullptr;
}

bool active() { return g_scr != nullptr; }

}  // namespace boot
