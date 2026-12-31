#include "ui_settings.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "alarms.h"
#include "backup.h"
#include "drivers/config_store.h"
#include "drivers/time_sync.h"
#include "net_task.h"
#include "pairs.h"
#include "settings.h"
#include "ui.h"

namespace ui_settings {
namespace {

using config_store::MAX_WATCH;
using config_store::Values;

Device g_dev = {nullptr, nullptr, nullptr};
const lv_font_t *const F14 = &lv_font_montserrat_14;
const lv_font_t *const F20 = &lv_font_montserrat_20;
const lv_font_t *const F24 = &lv_font_montserrat_24;
const lv_font_t *const F28 = &lv_font_montserrat_28;

enum Tile { Watch, Phone, Interval, Currency, Zone, Night, Card, Erase, TILES };
lv_obj_t *g_sub[TILES] = {};

struct Candles {
  uint16_t minutes;
  const char *name;
};
// Kraken's intervals, and what 720 candles of each cover.
const Candles CANDLES[] = {{1, "1 min, 12 hours"}, {5, "5 min, 2 days"},   {15, "15 min, 7 days"},  {30, "30 min, 15 days"},
                           {60, "1 hour, 30 days"}, {240, "4 hours, 4 months"}, {1440, "1 day, 2 years"}};
const char *const FIAT[] = {"EUR", "USD", "GBP", "CHF", "CAD", "AUD", "JPY"};

bool stored(bool ok) {
  if (!ok) {
    char m[160];
    snprintf(m, sizeof(m), "The setting could not be stored, so nothing was changed (%s).", settings::lastError());
    kit::problem("Not saved", m);
  }
  return ok;
}

void closed() {
  refresh();
  kit::go(nullptr);
}

// ---- one of several ----
void choice(const char *title, int n, const char *(*name)(int), int current, lv_event_cb_t cb) {
  lv_obj_t *p = kit::page(title, nullptr);
  for (int i = 0; i < n; ++i) {
    lv_obj_t *b = kit::button(p, 20 + (i % 3) * 257, 76 + (i / 3) * 88, 246, 76, kit::kTile, name(i), cb, i);
    kit::pick(b, i == current);
  }
}

void pageInterval() {
  int now = -1;
  for (int i = 0; i < 7; ++i) {
    now = CANDLES[i].minutes == config_store::values().chart_interval ? i : now;
  }
  choice("Chart interval", 7, [](int i) { return CANDLES[i].name; }, now, [](lv_event_t *e) {
    const uint16_t m = CANDLES[kit::arg(e)].minutes;
    if (stored(settings::change([m](Values &v) { v.chart_interval = m; }))) {
      net_task::setChartInterval(m);
      closed();
    }
  });
}

void pageCurrency() {
  int now = -1;
  for (int i = 0; i < 7; ++i) {
    now = strcmp(FIAT[i], config_store::values().fiat) == 0 ? i : now;
  }
  choice("Currency of the portfolio", 7, [](int i) { return FIAT[i]; }, now, [](lv_event_t *e) {
    const char *f = FIAT[kit::arg(e)];
    if (stored(settings::change([f](Values &v) { strlcpy(v.fiat, f, sizeof(v.fiat)); }))) {
      ui::setFiat(f);
      closed();
    }
  });
}

void pageZone() {
  int now = -1, n = 0;
  for (; time_sync::zoneName(n) != nullptr; ++n) {
    now = strcmp(time_sync::zoneName(n), config_store::values().timezone) == 0 ? n : now;
  }
  choice("Time zone", n, [](int i) { return time_sync::zoneName(static_cast<size_t>(i)); }, now, [](lv_event_t *e) {
    const char *z = time_sync::zoneName(static_cast<size_t>(kit::arg(e)));
    if (stored(settings::change([z](Values &v) { strlcpy(v.timezone, z, sizeof(v.timezone)); }))) {
      time_sync::setZone(z);
      closed();
    }
  });
}

// ---- night mode ----
struct NightDraft {
  bool on, wake;
  int from, to;
} g_n;
lv_obj_t *g_hour[2] = {};

lv_obj_t *toggle(lv_obj_t *p, int y, bool on, lv_event_cb_t cb) {
  lv_obj_t *s = lv_switch_create(p);
  lv_obj_set_size(s, 84, 44);
  lv_obj_set_pos(s, 696, y);
  lv_obj_set_style_bg_color(s, LV_COLOR_MAKE(0x52, 0x62, 0x7A), LV_PART_MAIN);
  lv_obj_set_style_bg_color(s, kit::kUp, static_cast<lv_style_selector_t>(LV_PART_INDICATOR) | LV_STATE_CHECKED);
  if (on) {
    lv_obj_add_state(s, LV_STATE_CHECKED);
  }
  lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, nullptr);
  return s;
}
bool isOn(lv_event_t *e) { return lv_obj_has_state(static_cast<lv_obj_t *>(lv_event_get_target(e)), LV_STATE_CHECKED); }

void showHours() {
  char b[8];
  snprintf(b, sizeof(b), "%02d:00", g_n.from);
  kit::setText(g_hour[0], b);
  snprintf(b, sizeof(b), "%02d:00", g_n.to);
  kit::setText(g_hour[1], b);
}

void onHour(lv_event_t *e) {
  const int a = kit::arg(e);  // 0/1: from -/+, 2/3: to -/+
  int &h = a < 2 ? g_n.from : g_n.to;
  const int step = (a & 1) ? 1 : 23;
  h = (h + step) % 24;
  if (g_n.from == g_n.to) {
    h = (h + step) % 24;  // the same hour twice would be a night of no length
  }
  showHours();
}

void pageNight() {
  const Values &c = config_store::values();
  g_n.on = c.night_from >= 0 && c.night_to >= 0;
  g_n.from = g_n.on ? c.night_from : 23;
  g_n.to = g_n.on ? c.night_to : 7;
  g_n.wake = c.alarm_wake != 0;
  lv_obj_t *p = kit::page("Night mode", nullptr);
  kit::label(p, 20, 78, 600, F24, kit::kText, "Dark at night");
  kit::label(p, 20, 110, 640, F20, kit::kMuted, "A touch lights the display for 30 seconds");
  toggle(p, 84, g_n.on, [](lv_event_t *e) { g_n.on = isOn(e); });
  static const char *const name[2] = {"From", "To"};
  for (int i = 0; i < 2; ++i) {
    const int x = 20 + i * 390;
    kit::label(p, x, 176, 70, F24, kit::kText, name[i]);
    kit::button(p, x + 80, 162, 64, 56, kit::kButton, LV_SYMBOL_MINUS, onHour, i * 2);
    g_hour[i] = kit::label(p, x + 148, 174, 104, F28, kit::kText, "");
    lv_obj_set_style_text_align(g_hour[i], LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    kit::button(p, x + 256, 162, 64, 56, kit::kButton, LV_SYMBOL_PLUS, onHour, i * 2 + 1);
  }
  showHours();
  kit::label(p, 20, 250, 660, F24, kit::kText, "An alarm lights the display");
  kit::label(p, 20, 282, 660, F20, kit::kMuted, "It stays on until you confirm the alarm");
  toggle(p, 256, g_n.wake, [](lv_event_t *e) { g_n.wake = isOn(e); });
  kit::button(p, 580, 364, 200, 60, kit::kGreen, "Save", [](lv_event_t *) {
    if (stored(settings::change([](Values &v) {
          v.night_from = static_cast<int8_t>(g_n.on ? g_n.from : -1);
          v.night_to = static_cast<int8_t>(g_n.on ? g_n.to : -1);
          v.alarm_wake = g_n.wake ? 1 : 0;
        }))) {
      closed();
    }
  });
}

// ---- watchlist ----
void pageWatch();

void onUp(lv_event_t *e) {
  const int i = kit::arg(e);
  if (stored(settings::change([i](Values &v) {
        char t[config_store::MAX_PAIR];
        memcpy(t, v.watch[i], sizeof(t));
        memcpy(v.watch[i], v.watch[i - 1], sizeof(t));
        memcpy(v.watch[i - 1], t, sizeof(t));
      }))) {
    ui::syncSymbols();
    kit::go(pageWatch);
  }
}

void onRemove(lv_event_t *e) {
  const int i = kit::arg(e);
  if (stored(settings::change([i](Values &v) {
        for (int k = i; k + 1 < v.watch_count; ++k) {
          memcpy(v.watch[k], v.watch[k + 1], sizeof(v.watch[k]));
        }
        --v.watch_count;
        memset(v.watch[v.watch_count], 0, sizeof(v.watch[0]));
      }))) {
    ui::syncSymbols();
    refresh();
    kit::go(pageWatch);
  }
}

void onPicked(const char *pair) {
  const Values &c = config_store::values();
  bool there = c.watch_count >= MAX_WATCH;
  for (int i = 0; i < c.watch_count; ++i) {
    there = there || strcmp(c.watch[i], pair) == 0;
  }
  if (!there && stored(settings::change([pair](Values &v) { strlcpy(v.watch[v.watch_count++], pair, sizeof(v.watch[0])); }))) {
    ui::syncSymbols();
    refresh();
  }
  kit::go(pageWatch);
}

void pageWatch() {
  const Values &c = config_store::values();
  lv_obj_t *p = kit::page("Watchlist", nullptr);
  char b[48];
  snprintf(b, sizeof(b), "%u of %u", static_cast<unsigned>(c.watch_count), static_cast<unsigned>(MAX_WATCH));
  kit::pageNote(kit::kMuted, b);
  lv_obj_t *l = kit::list(p, 56, 308);
  for (int i = 0; i < c.watch_count; ++i) {
    lv_obj_t *r = kit::box(l, 20, i * 64, 760, 64);
    lv_obj_set_style_border_color(r, kit::kLine, LV_PART_MAIN);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 1, LV_PART_MAIN);
    kit::label(r, 0, 18, 250, F24, kit::kText, c.watch[i]);
    int n = 0;
    for (size_t k = 0; k < alarms::count(); ++k) {
      n += strcmp(alarms::at(k)->pair, c.watch[i]) == 0;
    }
    char al[24] = "";
    if (n > 0) {
      snprintf(al, sizeof(al), "%d alarm%s", n, n == 1 ? "" : "s");
    }
    snprintf(b, sizeof(b), "%s%s%s", i == 0 ? "shown in Chart after start" : "", i == 0 && n > 0 ? ", " : "", al);
    kit::label(r, 254, 21, 356, F20, kit::kMuted, b);
    if (i > 0) {
      kit::button(r, 620, 8, 64, 48, kit::kButton, LV_SYMBOL_UP, onUp, i);
    }
    // The last one stays: without a pair there is no chart and no Focus.
    if (c.watch_count > 1) {
      kit::button(r, 696, 8, 64, 48, kit::kRed, "X", onRemove, i);
    }
  }
  if (c.watch_count < MAX_WATCH) {
    kit::button(p, 20, 374, 170, 54, kit::kGreen, "+ Add pair", [](lv_event_t *) { pickPair("Add pair", onPicked, pageWatch); });
  } else {
    kit::label(p, 20, 390, 600, F20, kit::kMuted, "The list is full. Remove a pair to add another.");
  }
}

// ---- search ----
struct Search {
  const char *title;
  void (*picked)(const char *);
  kit::Build back;
  char typed[12];
  char hit[4][pairs::NAME_LEN];
} g_s;
lv_obj_t *g_typed = nullptr, *g_info = nullptr, *g_hit[4] = {};

void refreshSearch() {
  char b[80] = "";
  size_t n = 0, total = 0;
  switch (pairs::state()) {
    case pairs::State::Ready:
      n = pairs::search(g_s.typed, config_store::values().fiat, g_s.hit, 4, &total);
      if (g_s.typed[0] == '\0') {
        snprintf(b, sizeof(b), "Type a coin, for example ETH");
      } else if (total == 0) {
        snprintf(b, sizeof(b), "Kraken has no pair with these letters");
      } else if (total > n) {
        snprintf(b, sizeof(b), "%u more: type on, or add / and the currency", static_cast<unsigned>(total - n));
      }
      break;
    case pairs::State::Failed:
      snprintf(b, sizeof(b), "%s. Trying again.", pairs::lastError());
      pairs::request();
      break;
    default:
      snprintf(b, sizeof(b), "Loading the list of pairs from Kraken ...");
      break;
  }
  kit::setText(g_info, b);
  kit::setText(g_typed, g_s.typed[0] != '\0' ? g_s.typed : " ");
  for (size_t i = 0; i < 4; ++i) {
    kit::show(g_hit[i], i < n);
    if (i < n) {
      kit::setText(lv_obj_get_child(g_hit[i], 0), g_s.hit[i]);
    }
  }
}

void onLetter(lv_event_t *e) {
  lv_obj_t *k = static_cast<lv_obj_t *>(lv_event_get_target(e));
  const char *t = lv_buttonmatrix_get_button_text(k, lv_buttonmatrix_get_selected_button(k));
  if (t == nullptr) {
    return;
  }
  const size_t n = strlen(g_s.typed);
  if (strcmp(t, "Del") == 0) {
    g_s.typed[n > 0 ? n - 1 : 0] = '\0';
  } else if (n + 1 < sizeof(g_s.typed)) {
    g_s.typed[n] = t[0];
    g_s.typed[n + 1] = '\0';
  }
  refreshSearch();
}

void pageSearch() {
  pairs::request();
  lv_obj_t *p = kit::page(g_s.title, g_s.back, true, refreshSearch);
  kit::label(p, 20, 80, 90, F20, kit::kMuted, "Search");
  lv_obj_t *f = kit::box(p, 110, 66, 670, 52);
  lv_obj_set_style_bg_color(f, kit::kTile, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(f, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_color(f, kit::kAccent, LV_PART_MAIN);
  lv_obj_set_style_border_width(f, 2, LV_PART_MAIN);
  lv_obj_set_style_radius(f, 8, LV_PART_MAIN);
  g_typed = kit::label(f, 14, 11, 630, F24, kit::kText, " ");
  for (int i = 0; i < 4; ++i) {
    g_hit[i] = kit::button(p, 20 + i * 192, 130, 184, 72, i == 0 ? kit::kTeal : kit::kButton, "",
                           [](lv_event_t *e) { g_s.picked(g_s.hit[kit::arg(e)]); }, i);
  }
  g_info = kit::label(p, 20, 212, 760, F20, kit::kMuted, "");
  static const char *const map[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n", "A", "S", "D", "F", "G",
                                    "H", "J", "K", "L", "\n", "Z", "X", "C", "V", "B", "N", "M", "/", "Del", ""};
  kit::keys(p, 8, 246, 784, 226, map, onLetter);
  refreshSearch();
}

// ---- card ----
bool g_secrets = false;
lv_obj_t *g_card_note = nullptr;

void pageCard() {
  g_secrets = false;  // off every time: the file is plain text
  lv_obj_t *p = kit::page("SD card", nullptr);
  kit::label(p, 24, 76, 520, F24, kit::kText, "Backup");
  kit::label(p, 24, 108, 540, F20, kit::kMuted, "Watchlist, alarms, chart, time and night mode");
  kit::button(p, 580, 78, 200, 56, kit::kGreen, "Back up now", [](lv_event_t *) {
    lv_obj_set_style_text_color(g_card_note, kit::kMuted, LV_PART_MAIN);
    kit::setText(g_card_note, "Writing ...");
    // Shortly after, so that this is on the glass while the card is busy.
    lv_timer_set_repeat_count(lv_timer_create([](lv_timer_t *) {
      const bool ok = backup::run(g_secrets);
      if (!kit::pageOpen() || g_card_note == nullptr) {
        return;
      }
      lv_obj_set_style_text_color(g_card_note, ok ? kit::kUp : kit::kDown, LV_PART_MAIN);
      kit::setText(g_card_note, !ok          ? backup::lastError()
                                : g_secrets ? "Saved, WITH password and key. Keep this card safe."
                                            : "Saved, without password and key. You can take the card out.");
    }, 100, nullptr), 1);
  });
  kit::label(p, 24, 160, 600, F20, kit::kText, "Include WiFi password and Kraken key");
  kit::label(p, 24, 188, 600, F14, kit::kMuted, "Anyone who has the card can then read them.");
  toggle(p, 160, false, [](lv_event_t *e) { g_secrets = isOn(e); });
  g_card_note = kit::label(p, 24, 222, 752, F20, kit::kMuted, "");
  lv_obj_add_event_cb(g_card_note, [](lv_event_t *) { g_card_note = nullptr; }, LV_EVENT_DELETE, nullptr);
  lv_obj_t *rule = kit::box(p, 24, 262, 752, 1);
  lv_obj_set_style_bg_color(rule, kit::kLine, LV_PART_MAIN);
  lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, LV_PART_MAIN);
  kit::label(p, 24, 290, 520, F24, kit::kText, "Restore");
  kit::text(p, 24, 322, 530, F20, kit::kMuted,
            "The display restarts and shows what is on the card before anything changes.");
  kit::button(p, 580, 296, 200, 56, kit::kButton, "Read card", [](lv_event_t *) {
    if (g_dev.restore != nullptr) {
      g_dev.restore();
    }
  });
}

// ---- phone, erase ----
void pagePhone() {
  lv_obj_t *p = kit::page("Phone setup", nullptr);
  kit::label(p, 40, 100, 720, F28, kit::kText, "Change WiFi or Kraken key?");
  kit::text(p, 40, 160, 720, F20, kit::kText,
            "The display restarts and opens its own WiFi for your phone. Until you are done there are no prices and no alarms.");
  kit::text(p, 40, 240, 720, F20, kit::kMuted, "Copy a new Kraken key on your phone first. You can cancel at any time.");
  kit::button(p, 40, 350, 150, 60, kit::kButton, "Cancel", [](lv_event_t *) { kit::go(nullptr); });
  kit::button(p, 560, 350, 200, 60, kit::kGreen, "Open setup", [](lv_event_t *) {
    if (g_dev.phone != nullptr) {
      g_dev.phone();
    }
  });
}

constexpr uint32_t ERASE_HOLD_MS = 3000;
uint32_t g_hold_at = 0;

void onEraseHold(lv_event_t *e) {
  lv_obj_t *b = static_cast<lv_obj_t *>(lv_event_get_target(e));
  lv_obj_t *l = lv_obj_get_child(b, 0);
  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
      g_hold_at = lv_tick_get();
      lv_label_set_text(l, "Keep holding ...");
      break;
    case LV_EVENT_LONG_PRESSED_REPEAT:
      if (g_dev.erase != nullptr && lv_tick_elaps(g_hold_at) >= ERASE_HOLD_MS) {
        g_dev.erase();
      }
      break;
    case LV_EVENT_RELEASED:
    case LV_EVENT_PRESS_LOST:
      lv_label_set_text(l, "Hold 3 s to erase");
      break;
    default:
      break;
  }
}

void pageErase() {
  lv_obj_t *p = kit::page("Erase everything", nullptr);
  kit::label(p, 40, 90, 720, F28, kit::kText, "Erase all settings on this display?");
  kit::text(p, 40, 145, 720, F20, kit::kText,
            "This removes the WiFi password, the Kraken key, the watchlist and all alarms. The display then starts again with "
            "the setup.");
  kit::text(p, 40, 235, 720, F20, kit::kMuted,
            "The SD card is not changed. To make the old key useless, also delete it on kraken.com.");
  kit::button(p, 40, 350, 150, 60, kit::kButton, "Cancel", [](lv_event_t *) { kit::go(nullptr); });
  lv_obj_t *b = kit::button(p, 520, 350, 240, 60, kit::kRed, "Hold 3 s to erase", nullptr);
  lv_obj_add_event_cb(b, onEraseHold, LV_EVENT_ALL, nullptr);
}

}  // namespace

void setDevice(const Device &d) { g_dev = d; }

void pickPair(const char *title, void (*picked)(const char *), kit::Build back) {
  g_s.title = title;
  g_s.picked = picked;
  g_s.back = back;
  g_s.typed[0] = '\0';
  kit::go(pageSearch);
}

void build(lv_obj_t *tab) {
  static const struct {
    const char *name;
    kit::Build page;
  } t[TILES] = {{"Watchlist", pageWatch}, {"Phone setup", pagePhone},   {"Chart interval", pageInterval},
                {"Currency", pageCurrency}, {"Time zone", pageZone},      {"Night mode", pageNight},
                {"SD card", pageCard},      {"Erase everything", pageErase}};
  for (int i = 0; i < TILES; ++i) {
    lv_obj_t *b = kit::button(tab, 12 + (i % 2) * 392, 8 + (i / 2) * 93, 384, 85, kit::kTile, "",
                              [](lv_event_t *e) { kit::go(t[kit::arg(e)].page); }, i);
    kit::label(b, 0, 5, 350, F24, i == Erase ? kit::kDown : kit::kText, t[i].name);
    g_sub[i] = kit::label(b, 0, 37, 350, F20, kit::kMuted, "");
  }
}

void refresh() {
  if (g_sub[0] == nullptr) {
    return;
  }
  const Values &c = config_store::values();
  char b[96];
  if (c.watch_count > 1) {
    snprintf(b, sizeof(b), "%s and %u more", c.watch[0], static_cast<unsigned>(c.watch_count - 1));
  } else {
    snprintf(b, sizeof(b), "%s", c.watch_count == 1 ? c.watch[0] : "empty");
  }
  kit::setText(g_sub[Watch], b);
  snprintf(b, sizeof(b), "Kraken key: %s, WiFi: %s", config_store::haveApiCredentials() ? "set" : "none", c.wifi_ssid);
  kit::setText(g_sub[Phone], b);
  const char *iv = "";
  for (const Candles &k : CANDLES) {
    iv = k.minutes == c.chart_interval ? k.name : iv;
  }
  kit::setText(g_sub[Interval], iv);
  kit::setText(g_sub[Currency], c.fiat);
  kit::setText(g_sub[Zone], c.timezone);
  if (c.night_from >= 0 && c.night_to >= 0) {
    snprintf(b, sizeof(b), "%02d:00 to %02d:00", c.night_from, c.night_to);
  } else {
    snprintf(b, sizeof(b), "off");
  }
  kit::setText(g_sub[Night], b);
  kit::setText(g_sub[Card], "Backup and restore");
  kit::setText(g_sub[Erase], "Back to first start");
}

}  // namespace ui_settings
