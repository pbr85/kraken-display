#include "kit.h"

#include <stdio.h>
#include <string.h>

namespace kit {
namespace {

lv_obj_t *g_root = nullptr;
lv_obj_t *g_banner = nullptr;
lv_obj_t *g_page = nullptr;
lv_obj_t *g_problem = nullptr;
lv_obj_t *g_shield = nullptr;
void (*g_tick)() = nullptr;
Build g_next = nullptr;
bool g_pending = false;

void onGo(void *) {
  if (!g_pending) {
    return;
  }
  g_pending = false;
  if (g_page != nullptr) {
    lv_obj_delete(g_page);
    g_page = nullptr;
  }
  g_tick = nullptr;
  if (g_next != nullptr) {
    g_next();
  }
}

void onBack(lv_event_t *e) { go(reinterpret_cast<Build>(lv_event_get_user_data(e))); }

void flat(lv_obj_t *o) {
  // The theme's shadow is a soft blur: expensive to draw, invisible here.
  lv_obj_set_style_shadow_width(o, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(o, 8, LV_PART_MAIN);
}

}  // namespace

void fmtPrice(char *out, size_t n, double v) {
  const double a = v < 0 ? -v : v;
  snprintf(out, n, a >= 1.0 || a == 0.0 ? "%.2f" : (a >= 0.01 ? "%.4f" : "%.8f"), v);
}

void setText(lv_obj_t *l, const char *t) {
  if (strcmp(lv_label_get_text(l), t) != 0) {
    lv_label_set_text(l, t);
  }
}

void show(lv_obj_t *o, bool visible) {
  if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) == visible) {
    if (visible) {
      lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
  }
}

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h) {
  lv_obj_t *o = lv_obj_create(parent);
  lv_obj_remove_style_all(o);
  lv_obj_set_size(o, w, h);
  lv_obj_set_pos(o, x, y);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  return o;
}

lv_obj_t *text(lv_obj_t *parent, int x, int y, int w, const lv_font_t *font, lv_color_t color, const char *t) {
  lv_obj_t *l = lv_label_create(parent);
  lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
  lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
  if (w > 0) {
    lv_obj_set_width(l, w);
  }
  lv_obj_set_pos(l, x, y);
  lv_label_set_text(l, t);
  return l;
}

lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, const lv_font_t *font, lv_color_t color, const char *t) {
  lv_obj_t *l = text(parent, x, y, w, font, color, t);
  if (w > 0) {
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_height(l, lv_font_get_line_height(font));
  }
  return l;
}

lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color, const char *t, lv_event_cb_t cb, int a) {
  lv_obj_t *b = lv_button_create(parent);
  lv_obj_set_size(b, w, h);
  lv_obj_set_pos(b, x, y);
  flat(b);
  lv_obj_set_style_border_color(b, kLine, LV_PART_MAIN);
  lv_obj_set_style_bg_color(b, color, LV_PART_MAIN);
  if (cb != nullptr) {
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<intptr_t>(a)));
  }
  lv_obj_t *l = lv_label_create(b);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(l, lv_color_white(), LV_PART_MAIN);
  lv_label_set_text(l, t);
  lv_obj_center(l);
  return b;
}

void setButton(lv_obj_t *b, lv_color_t color, const char *t) {
  lv_obj_t *l = lv_obj_get_child(b, 0);
  if (strcmp(lv_label_get_text(l), t) != 0) {
    lv_label_set_text(l, t);
    lv_obj_set_style_bg_color(b, color, LV_PART_MAIN);
  }
}

int arg(lv_event_t *e) { return static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))); }

void pick(lv_obj_t *b, bool on) {
  lv_obj_set_style_bg_color(b, on ? kPicked : kTile, LV_PART_MAIN);
  lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
  lv_obj_set_style_border_color(b, on ? kAccent : kLine, LV_PART_MAIN);
}

lv_obj_t *keys(lv_obj_t *parent, int x, int y, int w, int h, const char *const *map, lv_event_cb_t cb) {
  lv_obj_t *k = lv_buttonmatrix_create(parent);
  lv_obj_set_size(k, w, h);
  lv_obj_set_pos(k, x, y);
  lv_buttonmatrix_set_map(k, map);
  lv_obj_set_style_bg_opa(k, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_border_width(k, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(k, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_gap(k, 8, LV_PART_MAIN);
  lv_obj_set_style_radius(k, 8, LV_PART_ITEMS);
  lv_obj_set_style_shadow_width(k, 0, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(k, kTile, LV_PART_ITEMS);
  lv_obj_set_style_bg_color(k, kTeal, static_cast<lv_style_selector_t>(LV_PART_ITEMS) | LV_STATE_PRESSED);
  lv_obj_set_style_text_color(k, kText, LV_PART_ITEMS);
  lv_obj_set_style_text_font(k, &lv_font_montserrat_24, LV_PART_ITEMS);
  lv_obj_add_event_cb(k, cb, LV_EVENT_VALUE_CHANGED, nullptr);
  return k;
}

lv_obj_t *list(lv_obj_t *parent, int y, int h) {
  lv_obj_t *o = box(parent, 0, y, 800, h);
  lv_obj_add_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(o, LV_DIR_VER);
  // A frame of this costs ~100 ms (ui.cpp, at the tab content): no
  // after-run, no bounce.
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLL_ELASTIC);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLL_MOMENTUM);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
  return o;
}

void begin(lv_obj_t *screen, lv_obj_t *banner) {
  g_root = screen;
  g_banner = banner;
}

void go(Build build) {
  g_next = build;
  g_pending = true;
  lv_async_call(onGo, nullptr);
}

bool pageOpen() { return g_page != nullptr; }

lv_obj_t *page(const char *title, Build back, bool full, void (*tick)()) {
  g_tick = tick;
  g_page = box(g_root, 0, 0, 800, full ? 480 : 480 - 36);
  lv_obj_set_style_bg_color(g_page, kBg, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(g_page, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_add_flag(g_page, LV_OBJ_FLAG_CLICKABLE);  // nothing falls through to the tabs
  lv_obj_t *b = box(g_page, 0, 0, 110, 56);
  lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(b, onBack, LV_EVENT_CLICKED, reinterpret_cast<void *>(back));
  label(b, 14, 16, 0, &lv_font_montserrat_20, kAccent, LV_SYMBOL_LEFT " Back");
  label(g_page, 116, 14, 440, &lv_font_montserrat_24, kText, title);
  lv_obj_t *rule = box(g_page, 0, 55, 800, 1);
  lv_obj_set_style_bg_color(rule, kLine, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, LV_PART_MAIN);
  if (g_banner != nullptr) {
    lv_obj_move_foreground(g_banner);
  }
  return g_page;
}

lv_obj_t *pageNote(lv_color_t color, const char *t) {
  lv_obj_t *l = label(g_page, 560, 17, 220, &lv_font_montserrat_20, color, t);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
  return l;
}

void tick() {
  if (g_tick != nullptr) {
    g_tick();
  }
}

void problem(const char *title, const char *t) {
  if (g_problem != nullptr) {
    lv_obj_delete(g_problem);
  }
  g_problem = box(lv_layer_top(), 0, 0, 800, 480);
  lv_obj_set_style_bg_color(g_problem, kBg, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(g_problem, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_add_flag(g_problem, LV_OBJ_FLAG_CLICKABLE);
  text(g_problem, 60, 120, 680, &lv_font_montserrat_28, kDown, title);
  text(g_problem, 60, 200, 680, &lv_font_montserrat_20, kText, t);
  button(g_problem, 60, 350, 160, 56, kButton, "OK", [](lv_event_t *) {
    lv_obj_delete_async(g_problem);
    g_problem = nullptr;
  });
}

void shield(bool on) {
  if (on == (g_shield != nullptr)) {
    return;
  }
  if (on) {
    g_shield = box(lv_layer_sys(), 0, 0, 800, 480);
    lv_obj_add_flag(g_shield, LV_OBJ_FLAG_CLICKABLE);
    return;
  }
  lv_obj_delete(g_shield);
  g_shield = nullptr;
  // The finger is still down: without this the same touch would go on to
  // press what was behind.
  for (lv_indev_t *i = lv_indev_get_next(nullptr); i != nullptr; i = lv_indev_get_next(i)) {
    lv_indev_wait_release(i);
  }
}

}  // namespace kit
