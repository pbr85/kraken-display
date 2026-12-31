#include "ui_alarms.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "alarms.h"
#include "drivers/config_store.h"
#include "kit.h"
#include "market.h"
#include "net_task.h"
#include "ui.h"
#include "ui_settings.h"

namespace ui_alarms {
namespace {

using config_store::MAX_ALARMS;
using config_store::NO_OUTPUT;

constexpr int ROW_H = 64;

struct Row {
  lv_obj_t *box, *pair, *cond, *sub, *out, *state, *button;
  bool confirms;  // what the button says: OK, or X
};
Row g_row[MAX_ALARMS];
lv_obj_t *g_list = nullptr, *g_empty = nullptr, *g_add = nullptr, *g_hist = nullptr, *g_count = nullptr;

struct Draft {
  int index;  // the alarm being changed, or -1
  char pair[config_store::MAX_PAIR];
  bool above;
  uint8_t output;
  char level[16];
  bool untouched;  // the first digit replaces what is there
};
Draft g_d = {-1, "", true, NO_OUTPUT, "", true};

// Parts of the level page.
lv_obj_t *g_dir[2], *g_out[3], *g_level = nullptr, *g_far = nullptr, *g_now = nullptr;

double priceOf(const char *pair) {
  net_task::Lock lock;
  const market::Tick *t = market::find(pair);
  return t != nullptr ? t->last : 0.0;
}

void afterChange(bool ok, const char *what) {
  if (!ok) {
    char m[160];
    snprintf(m, sizeof(m), "%s, but it could not be stored (%s). It is gone after the next start.", what, alarms::lastError());
    kit::problem("Not saved", m);
  }
  ui::syncSymbols();
  refresh();
}

// ---- level ----
void pageLevel();
void pagePair();

void refreshLevel() {
  const double now = priceOf(g_d.pair);
  char b[64], p[24];
  if (now > 0.0) {
    kit::fmtPrice(p, sizeof(p), now);
    snprintf(b, sizeof(b), "now %s", p);
  } else {
    snprintf(b, sizeof(b), "no price yet");
  }
  kit::setText(g_now, b);
  if (g_d.level[0] == '\0' && g_d.untouched && now > 0.0) {
    kit::fmtPrice(g_d.level, sizeof(g_d.level), now);
  }
  kit::setText(g_level, g_d.level[0] != '\0' ? g_d.level : " ");
  const double level = strtod(g_d.level, nullptr);
  lv_color_t color = kit::kMuted;
  if (level <= 0.0) {
    snprintf(b, sizeof(b), "Enter a price above 0");
  } else if (now <= 0.0) {
    b[0] = '\0';
  } else {
    const double pct = (level / now - 1.0) * 100.0;
    const bool met = g_d.above ? now > level : now < level;
    if (met) {
      snprintf(b, sizeof(b), "Already %s: fires at once", g_d.above ? "above" : "below");
      color = kit::kDown;
    } else if (fabs(pct) < 0.05) {
      snprintf(b, sizeof(b), "Right at the price now");
    } else {
      snprintf(b, sizeof(b), "%.1f %% %s the price now", fabs(pct), pct > 0 ? "above" : "below");
    }
  }
  lv_obj_set_style_text_color(g_far, color, LV_PART_MAIN);
  kit::setText(g_far, b);
  kit::pick(g_dir[0], g_d.above);
  kit::pick(g_dir[1], !g_d.above);
  for (int i = 0; i < 3; ++i) {
    kit::pick(g_out[i], g_d.output == (i == 0 ? NO_OUTPUT : i - 1));
  }
}

void onKey(lv_event_t *e) {
  lv_obj_t *k = static_cast<lv_obj_t *>(lv_event_get_target(e));
  const char *t = lv_buttonmatrix_get_button_text(k, lv_buttonmatrix_get_selected_button(k));
  if (t == nullptr) {
    return;
  }
  size_t n = strlen(g_d.level);
  if (strcmp(t, "Del") == 0) {
    g_d.level[n > 0 ? n - 1 : 0] = '\0';
  } else {
    if (g_d.untouched) {
      g_d.level[0] = '\0';
      n = 0;
    }
    if (n < 12 && !(t[0] == '.' && strchr(g_d.level, '.') != nullptr)) {
      g_d.level[n] = t[0];
      g_d.level[n + 1] = '\0';
    }
  }
  g_d.untouched = false;
  refreshLevel();
}

void onStep(lv_event_t *e) {
  double level = strtod(g_d.level, nullptr);
  if (level <= 0.0) {
    level = priceOf(g_d.pair);
  }
  if (level > 0.0) {
    kit::fmtPrice(g_d.level, sizeof(g_d.level), level * (1.0 + kit::arg(e) / 100.0));
    g_d.untouched = true;
    refreshLevel();
  }
}

void leaveLevel() {
  g_d.pair[0] = '\0';
  ui::syncSymbols();
  kit::go(nullptr);
}

void onSave(lv_event_t *) {
  const float level = strtof(g_d.level, nullptr);
  if (!(level > 0.0f)) {
    return;  // the page already says what is missing
  }
  const bool ok = g_d.index >= 0 ? alarms::set(static_cast<size_t>(g_d.index), g_d.pair, g_d.above, level, g_d.output)
                                 : alarms::add(g_d.pair, g_d.above, level, g_d.output);
  if (!ok) {
    kit::problem("No room", "There are 8 alarms already. Remove one first.");
    return;
  }
  const bool stored = alarms::save();
  leaveLevel();
  afterChange(stored, "The alarm is set");
}

void backFromLevel() {
  if (g_d.index >= 0) {
    leaveLevel();
  } else {
    pagePair();
  }
}

void pageLevel() {
  lv_obj_t *p = kit::page(g_d.pair, backFromLevel, true, refreshLevel);
  g_now = kit::pageNote(kit::kMuted, "");
  const lv_font_t *small = &lv_font_montserrat_14;
  kit::label(p, 20, 66, 300, small, kit::kMuted, "Tell me when the price");
  auto dir = [](lv_event_t *e) {
    g_d.above = kit::arg(e) == 0;
    refreshLevel();
  };
  g_dir[0] = kit::button(p, 20, 88, 208, 52, kit::kTile, "rises above", dir, 0);
  g_dir[1] = kit::button(p, 236, 88, 208, 52, kit::kTile, "falls below", dir, 1);
  char b[32];
  const char *slash = strchr(g_d.pair, '/');
  snprintf(b, sizeof(b), "Level in %s", slash != nullptr ? slash + 1 : "?");
  kit::label(p, 20, 156, 300, small, kit::kMuted, b);
  lv_obj_t *field = kit::box(p, 20, 178, 424, 60);
  lv_obj_set_style_bg_color(field, kit::kTile, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(field, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_color(field, kit::kAccent, LV_PART_MAIN);
  lv_obj_set_style_border_width(field, 2, LV_PART_MAIN);
  lv_obj_set_style_radius(field, 8, LV_PART_MAIN);
  g_level = kit::label(field, 14, 13, 390, &lv_font_montserrat_28, kit::kText, " ");
  g_far = kit::label(p, 20, 246, 424, &lv_font_montserrat_20, kit::kMuted, "");
  static const int step[4] = {-5, -1, 1, 5};
  for (int i = 0; i < 4; ++i) {
    snprintf(b, sizeof(b), "%+d %%", step[i]);
    kit::pick(kit::button(p, 20 + i * 108, 290, 100, 48, kit::kTile, b, onStep, step[i]), false);
  }
  kit::label(p, 20, 356, 300, small, kit::kMuted, "Also switch an output");
  auto out = [](lv_event_t *e) {
    g_d.output = static_cast<uint8_t>(kit::arg(e));
    refreshLevel();
  };
  g_out[0] = kit::button(p, 20, 378, 148, 52, kit::kTile, "Display only", out, NO_OUTPUT);
  g_out[1] = kit::button(p, 176, 378, 130, 52, kit::kTile, "Output 1", out, 0);
  g_out[2] = kit::button(p, 314, 378, 130, 52, kit::kTile, "Output 2", out, 1);
  static const char *const map[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n", ".", "0", "Del", ""};
  kit::keys(p, 468, 72, 312, 284, map, onKey);
  kit::button(p, 468, 366, 312, 64, kit::kGreen, "Save alarm", onSave);
  refreshLevel();
}

// ---- pair ----
void toLevel(const char *pair) {
  strlcpy(g_d.pair, pair, sizeof(g_d.pair));
  g_d.level[0] = '\0';
  g_d.untouched = true;
  market::addSymbol(pair);
  kit::go(pageLevel);
}

void pagePair() {
  if (g_d.pair[0] != '\0') {  // back from the level: no longer wanted
    g_d.pair[0] = '\0';
    ui::syncSymbols();
  }
  lv_obj_t *p = kit::page("New alarm: which pair?", nullptr);
  const config_store::Values &cfg = config_store::values();
  for (int i = 0; i <= cfg.watch_count; ++i) {
    const int x = 20 + (i % 3) * 257, y = 72 + (i / 3) * 120;
    if (i == cfg.watch_count) {
      lv_obj_t *b = kit::button(p, x, y, 246, 108, kit::kBg, "Other pair",
                                [](lv_event_t *) { ui_settings::pickPair("New alarm: which pair?", toLevel, pagePair); });
      kit::pick(b, false);
      lv_obj_set_style_bg_color(b, kit::kBg, LV_PART_MAIN);
      continue;
    }
    lv_obj_t *b = kit::button(p, x, y, 246, 108, kit::kTile, "", [](lv_event_t *e) {
      toLevel(config_store::values().watch[kit::arg(e)]);
    }, i);
    char now[24] = "...";
    const double v = priceOf(cfg.watch[i]);
    if (v > 0.0) {
      kit::fmtPrice(now, sizeof(now), v);
    }
    kit::label(b, 0, 14, 216, &lv_font_montserrat_24, kit::kText, cfg.watch[i]);
    kit::label(b, 0, 52, 216, &lv_font_montserrat_20, kit::kMuted, now);
  }
}

// ---- history ----
void pageHistory() {
  lv_obj_t *p = kit::page("Alarm history", nullptr);
  kit::pageNote(kit::kMuted, "since the last start");
  static const int x[5] = {20, 176, 326, 500, 650};
  static const int w[5] = {150, 144, 168, 144, 140};
  static const char *const head[5] = {"Time", "Pair", "Alarm", "Price then", "What"};
  for (int c = 0; c < 5; ++c) {
    kit::label(p, x[c], 64, w[c], &lv_font_montserrat_14, kit::kMuted, head[c]);
  }
  if (alarms::historyCount() == 0) {
    kit::label(p, 20, 110, 700, &lv_font_montserrat_20, kit::kText, "Nothing yet.");
    return;
  }
  lv_obj_t *l = kit::list(p, 88, kit::BANNER_Y - 88);
  for (size_t i = 0; i < alarms::historyCount(); ++i) {
    const alarms::HistoryEntry *e = alarms::historyAt(i);
    char when[24] = "--:--", cond[40], price[24], v[24];
    if (e->epoch != 0) {
      const time_t t = static_cast<time_t>(e->epoch);
      struct tm tmv;
      localtime_r(&t, &tmv);
      strftime(when, sizeof(when), "%d.%m. %H:%M", &tmv);
    }
    kit::fmtPrice(v, sizeof(v), e->level);
    snprintf(cond, sizeof(cond), "%s %s", e->above ? "above" : "below", v);
    kit::fmtPrice(price, sizeof(price), e->price);
    const bool fired = e->event == alarms::Event::FIRED;
    const char *what = fired ? "Fired" : (e->event == alarms::Event::ACKED ? "Confirmed" : "Armed again");
    const char *const cell[5] = {when, e->pair, cond, price, what};
    const int y = static_cast<int>(i) * 44;
    for (int c = 0; c < 5; ++c) {
      kit::label(l, x[c], y + 10, w[c], &lv_font_montserrat_20,
                 c == 0 ? kit::kMuted : (c == 4 && fired ? kit::kDown : kit::kText), cell[c]);
    }
  }
}

// ---- the list ----
void onAdd(lv_event_t *) {
  if (alarms::count() >= MAX_ALARMS) {
    kit::problem("No room", "There are 8 alarms already. Remove one first.");
    return;
  }
  g_d = {-1, "", true, NO_OUTPUT, "", true};
  kit::go(pagePair);
}

void onRow(lv_event_t *e) {
  const int i = kit::arg(e);
  const alarms::Status *a = alarms::at(static_cast<size_t>(i));
  if (a == nullptr) {
    return;
  }
  g_d.index = i;
  strlcpy(g_d.pair, a->pair, sizeof(g_d.pair));
  g_d.above = a->above;
  g_d.output = a->output;
  kit::fmtPrice(g_d.level, sizeof(g_d.level), a->level);
  g_d.untouched = true;
  kit::go(pageLevel);
}

void onButton(lv_event_t *e) {
  const size_t i = static_cast<size_t>(kit::arg(e));
  // By what the button said, not by the state now: an alarm that fires
  // under the finger must not be deleted by a tap meant for "OK", or
  // confirmed unseen by one meant for "X".
  const alarms::Status *a = alarms::at(i);
  if (a == nullptr || g_row[i].confirms != (a->state == alarms::State::FIRED)) {
    refresh();
    return;
  }
  if (g_row[i].confirms) {
    alarms::acknowledge(i);
    ui::refreshBanner();
    refresh();
  } else if (alarms::remove(i)) {
    afterChange(alarms::save(), "The alarm is removed");
  }
}

}  // namespace

const char *draftPair() { return g_d.pair; }

void build(lv_obj_t *tab) {
  g_list = kit::list(tab, 0, 316);
  for (size_t i = 0; i < MAX_ALARMS; ++i) {
    Row &r = g_row[i];
    const int a = static_cast<int>(i);
    r.box = kit::box(g_list, 0, a * ROW_H, 800, ROW_H);
    lv_obj_set_style_border_color(r.box, kit::kLine, LV_PART_MAIN);
    lv_obj_set_style_border_side(r.box, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(r.box, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(r.box, LV_COLOR_MAKE(0x4A, 0x1A, 0x1C), LV_PART_MAIN);
    lv_obj_add_flag(r.box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(r.box, onRow, LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<intptr_t>(a)));
    r.pair = kit::label(r.box, 20, 18, 160, &lv_font_montserrat_24, kit::kText, "");
    r.cond = kit::label(r.box, 184, 9, 300, &lv_font_montserrat_20, kit::kText, "");
    r.sub = kit::label(r.box, 184, 37, 310, &lv_font_montserrat_14, kit::kMuted, "");
    r.out = kit::label(r.box, 496, 23, 92, &lv_font_montserrat_14, kit::kMuted, "");
    r.state = kit::label(r.box, 592, 20, 116, &lv_font_montserrat_20, kit::kText, "");
    r.button = kit::button(r.box, 716, 8, 64, 48, kit::kRed, "X", onButton, a);
    r.confirms = false;
  }
  g_add = kit::button(tab, 20, 324, 170, 52, kit::kGreen, "+ Add alarm", onAdd);
  g_hist = kit::button(tab, 202, 324, 120, 52, kit::kButton, "History", [](lv_event_t *) { kit::go(pageHistory); });
  g_count = kit::label(tab, 660, 338, 120, &lv_font_montserrat_20, kit::kMuted, "");
  lv_obj_set_style_text_align(g_count, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

  g_empty = kit::box(tab, 0, 0, 800, 310);
  lv_obj_t *t = kit::label(g_empty, 100, 110, 600, &lv_font_montserrat_28, kit::kText, "No alarms yet");
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  t = kit::text(g_empty, 140, 160, 520, &lv_font_montserrat_20, kit::kMuted,
                "The display tells you when a price rises above or falls below a level you choose.");
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

void refresh() {
  if (g_list == nullptr) {
    return;
  }
  const size_t n = alarms::count();
  kit::show(g_empty, n == 0);
  char b[80], v[24], now[24];
  for (size_t i = 0; i < MAX_ALARMS; ++i) {
    Row &r = g_row[i];
    kit::show(r.box, i < n);
    if (i >= n) {
      continue;
    }
    const alarms::Status &a = *alarms::at(i);
    const bool fired = a.state == alarms::State::FIRED;
    const double price = priceOf(a.pair);
    kit::setText(r.pair, a.pair);
    kit::fmtPrice(v, sizeof(v), a.level);
    snprintf(b, sizeof(b), "%s %s", a.above ? "above" : "below", v);
    kit::setText(r.cond, b);
    kit::fmtPrice(now, sizeof(now), price);
    if (price <= 0.0) {
      snprintf(b, sizeof(b), "waiting for a price");
    } else if (fired) {
      char when[16] = "";
      if (a.fired_at != 0) {
        const time_t t = static_cast<time_t>(a.fired_at);
        struct tm tmv;
        localtime_r(&t, &tmv);
        strftime(when, sizeof(when), " at %H:%M", &tmv);
      }
      snprintf(b, sizeof(b), "now %s, fired%s", now, when);
    } else if (a.state == alarms::State::ACKED) {
      snprintf(b, sizeof(b), "now %s, re-arms %s %s", now, a.above ? "below" : "above", v);
    } else {
      snprintf(b, sizeof(b), "now %s, %.1f %% to go", now, fabs(a.level / price - 1.0) * 100.0);
    }
    kit::setText(r.sub, b);
    kit::setText(r.out, a.output == 0 ? "Output 1" : (a.output == 1 ? "Output 2" : "Display only"));
    kit::setText(r.state, fired ? "Fired" : (a.state == alarms::State::ACKED ? "Confirmed" : "Armed"));
    lv_obj_set_style_text_color(r.state, fired ? kit::kDown : (a.state == alarms::State::ACKED ? kit::kMuted : kit::kUp),
                                LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r.box, fired ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    r.confirms = fired;
    kit::setButton(r.button, fired ? kit::kTeal : kit::kRed, fired ? "OK" : "X");
  }
  snprintf(b, sizeof(b), "%u of %u", static_cast<unsigned>(n), static_cast<unsigned>(MAX_ALARMS));
  kit::setText(g_count, b);
}

}  // namespace ui_alarms
