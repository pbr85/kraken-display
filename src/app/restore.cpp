#include "restore.h"

#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "drivers/sdcard.h"
#include "drivers/settings_store.h"
#include "kit.h"

namespace restore {
namespace {

using config_store::Values;

constexpr lv_color_t kBg = LV_COLOR_MAKE(0x10, 0x18, 0x28);
constexpr lv_color_t kText = LV_COLOR_MAKE(0xE6, 0xED, 0xF3);
constexpr lv_color_t kMuted = LV_COLOR_MAKE(0x9F, 0xB3, 0xC8);
constexpr lv_color_t kDown = LV_COLOR_MAKE(0xF2, 0x5F, 0x5C);
constexpr lv_color_t kButton = LV_COLOR_MAKE(0x2A, 0x3B, 0x5C);
constexpr lv_color_t kGreen = LV_COLOR_MAKE(0x2E, 0x7D, 0x32);

enum class Want : uint8_t { Nothing, Read, Store, Cancel };

lv_obj_t *g_scr = nullptr;
Values g_current;  // what the device has; only meaningful with g_have_current
bool g_have_current = false;
Values g_merged;   // what Restore would store

// The two files a card may hold. Both are read at once, so that the card is
// mounted once and may be pulled while a person decides.
struct File {
  const char *name, *path;
  bool exists, ok;
  char when[20];
  char why[128];
  Values v;
};
File *g_file = nullptr;  // two, on the heap: 2 KB used once in a while
int g_picked = 0;
const char *g_notice = nullptr;
Want g_want = Want::Nothing;
const char *g_state = "";

void onRead(lv_event_t *) { g_want = Want::Read; }
void onStore(lv_event_t *) { g_want = Want::Store; }
void showPicked();
void onPick(lv_event_t *e) {
  g_picked = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  showPicked();
}
void onCancel(lv_event_t *) { g_want = Want::Cancel; }

lv_obj_t *label(int x, int y, int w, const lv_font_t *font, lv_color_t color, const char *text) {
  lv_obj_t *l = lv_label_create(g_scr);
  lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
  lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
  lv_obj_set_width(l, w);
  lv_obj_set_pos(l, x, y);
  lv_label_set_text(l, text);
  return l;
}

void button(const char *text, int x, int w, lv_color_t color, lv_event_cb_t cb) {
  lv_obj_t *b = lv_button_create(g_scr);
  lv_obj_set_size(b, w, 56);
  lv_obj_set_pos(b, x, 404);
  lv_obj_set_style_bg_color(b, color, LV_PART_MAIN);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *l = lv_label_create(b);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_label_set_text(l, text);
  lv_obj_center(l);
}

void frame() {
  lv_obj_clean(g_scr);
  label(24, 14, 740, &lv_font_montserrat_24, kText, "Restore from SD card");
  if (g_notice != nullptr) {
    label(24, 46, 752, &lv_font_montserrat_14, kMuted, g_notice);
  }
  for (int i = 0; g_file != nullptr && i < 2; ++i) {
    if (!g_file[i].exists) {
      continue;
    }
    lv_obj_t *b = lv_button_create(g_scr);
    lv_obj_set_size(b, 370, 68);
    lv_obj_set_pos(b, 24 + (i == 1 && g_file[0].exists ? 382 : 0), 72);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, LV_COLOR_MAKE(0x1A, 0x25, 0x38), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(b, i == g_picked ? kit::kAccent : kit::kLine, LV_PART_MAIN);
    lv_obj_add_event_cb(b, onPick, LV_EVENT_CLICKED, reinterpret_cast<void *>(static_cast<intptr_t>(i)));
    char t[80];
    snprintf(t, sizeof(t), "%s\n%s, %s", i == 0 ? "Backup" : "Your own file", g_file[i].name, g_file[i].when);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_label_set_text(l, t);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
  }
  button("Cancel", 24, 150, kButton, onCancel);
}

void showProblem(const char *what, const char *why, const char *todo) {
  g_state = what;
  frame();
  label(24, 160, 752, &lv_font_montserrat_28, kDown, what);
  label(24, 210, 752, &lv_font_montserrat_20, kText, why);
  label(24, 300, 752, &lv_font_montserrat_20, kMuted, todo);
  button("Read card again", 556, 220, kGreen, onRead);
}

void row(int i, const char *what, const char *value) {
  const int y = 156 + i * 40;
  label(24, y, 190, &lv_font_montserrat_20, kMuted, what);
  lv_obj_t *v = label(224, y, 552, &lv_font_montserrat_20, kText, value);
  lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
  lv_obj_set_height(v, 26);
}

void showFile(const Values &file) {
  g_state = "waiting for a person to confirm";
  frame();
  char b[config_store::MAX_WATCH * (config_store::MAX_PAIR + 2) + 1] = "";
  size_t n = 0;
  for (uint8_t i = 0; i < file.watch_count; ++i) {
    n += snprintf(b + n, sizeof(b) - n, "%s%s", i > 0 ? ", " : "", file.watch[i]);
  }
  row(0, "Watchlist", file.watch_count > 0 ? b : "empty");
  snprintf(b, sizeof(b), "%u", static_cast<unsigned>(file.alarm_count));
  row(1, "Alarms", b);
  snprintf(b, sizeof(b), "%u min candles, %s", static_cast<unsigned>(file.chart_interval), file.timezone);
  row(2, "Chart, time zone", b);
  if (file.night_from >= 0 && file.night_to >= 0) {
    snprintf(b, sizeof(b), "%s, night %02d:00 to %02d:00", file.fiat, file.night_from, file.night_to);
  } else {
    snprintf(b, sizeof(b), "%s, no night mode", file.fiat);
  }
  row(3, "Currency, night", b);
  row(4, "WiFi", file.wifi_ssid[0] != '\0' ? file.wifi_ssid : "not in this file, yours is kept");
  row(5, "Kraken key",
      file.api_key[0] != '\0'      ? "set"
      : g_merged.api_key[0] != '\0' ? "not in this file, yours is kept"
                                    : "none: prices only, no portfolio");
  button("Read card again", 190, 220, kButton, onRead);
  button(g_have_current ? "Replace my settings" : "Load", 516, 260, kGreen, onStore);
}

void showPicked() {
  const char *why = "";
  const File &f = g_file[g_picked];
  if (!f.ok) {
    showProblem("The file was not accepted", f.why, "Nothing was changed. Correct the file on a computer, then read again.");
  } else if (!merge(f.v, g_current, &g_merged, &why)) {
    showProblem("The file is not complete", why, "Nothing was changed. Correct the file on a computer, then read again.");
  } else {
    showFile(f.v);
  }
}

void readFile(File *f, bool own) {
  bool missing = false;
  f->ok = config_store::parse(f->path, &f->v, &missing);
  f->exists = !missing;
  // Alarms set on the glass before m31 are in a file of their own. A bad
  // line there refuses the whole restore, like one in kraken.conf.
  if (f->ok && own) {
    f->ok = config_store::parseAlarms("/sd/alarms.conf", &f->v);
  }
  snprintf(f->why, sizeof(f->why), "%s", config_store::lastError());
  snprintf(f->when, sizeof(f->when), "undated");
  struct stat st;
  if (f->exists && stat(f->path, &st) == 0 && st.st_mtime > 1600000000) {
    struct tm t;
    localtime_r(&st.st_mtime, &t);
    strftime(f->when, sizeof(f->when), "%d.%m.%y %H:%M", &t);
  }
}

void dropFiles() {
  if (g_file != nullptr) {
    settings_store::wipe(g_file, 2 * sizeof(File));
    free(g_file);
    g_file = nullptr;
  }
}

void readCard() {
  dropFiles();
  g_file = static_cast<File *>(calloc(2, sizeof(File)));
  if (g_file == nullptr) {
    showProblem("No memory to read the card", "", "Switch the power off and on.");
    return;
  }
  g_file[0].name = "kraken-backup.conf";
  g_file[0].path = "/sd/kraken-backup.conf";
  g_file[1].name = "kraken.conf";
  g_file[1].path = "/sd/kraken.conf";
  const bool card = sdcard::begin();
  if (card) {
    readFile(&g_file[0], false);
    readFile(&g_file[1], true);
  }
  sdcard::end();
  if (!card) {
    showProblem("No microSD card answered",
                sdcard::lastError()[0] != '\0' ? sdcard::lastError()
                                               : "None inserted, not seated, or not FAT-formatted.",
                "Insert a card with a backup or a kraken.conf on it, then read again.");
  } else if (!g_file[0].exists && !g_file[1].exists) {
    showProblem("Nothing to restore on this card", "There is no kraken-backup.conf and no kraken.conf on it.",
                "Copy docs/kraken.conf.example from the project to the card as kraken.conf and fill it in.");
  } else {
    g_picked = g_file[0].exists ? 0 : 1;
    showPicked();
  }
}

}  // namespace

bool merge(const Values &file, const Values &current, Values *out, const char **why) {
  *out = file;
  if (file.wifi_ssid[0] == '\0') {
    if (file.wifi_pass[0] != '\0') {
      *why = "It has a wifi_pass but no wifi_ssid.";
      return false;
    }
    memcpy(out->wifi_ssid, current.wifi_ssid, sizeof(out->wifi_ssid));
    memcpy(out->wifi_pass, current.wifi_pass, sizeof(out->wifi_pass));
  }
  if ((file.api_key[0] == '\0') != (file.api_secret[0] == '\0')) {
    *why = "api_key and api_secret belong together. Fill in both, or neither.";
    return false;
  }
  if (file.api_key[0] == '\0') {
    memcpy(out->api_key, current.api_key, sizeof(out->api_key));
    memcpy(out->api_secret, current.api_secret, sizeof(out->api_secret));
  }
  if (out->wifi_ssid[0] == '\0') {
    *why = "It names no WiFi (wifi_ssid), and the display has none stored.";
    return false;
  }
  return true;
}

void begin(const Values *current, const char *notice) {
  memset(&g_current, 0, sizeof(g_current));
  g_have_current = current != nullptr;
  if (g_have_current) {
    g_current = *current;
  }
  g_notice = notice;
  g_scr = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(g_scr, kBg, LV_PART_MAIN);
  lv_obj_set_style_pad_all(g_scr, 0, LV_PART_MAIN);
  lv_obj_remove_flag(g_scr, LV_OBJ_FLAG_SCROLLABLE);
  readCard();
  lv_screen_load(g_scr);
}

Result step() {
  const Want w = g_want;
  g_want = Want::Nothing;
  Result r = Result::Waiting;
  switch (w) {
    case Want::Nothing:
      return r;
    case Want::Read:
      readCard();
      return r;
    case Want::Cancel:
      r = Result::Cancelled;
      break;
    case Want::Store:
      if (!settings_store::save(g_merged)) {
        showProblem("The settings could not be stored", settings_store::lastError(), "Try again, or switch the power off and on.");
        return r;
      }
      config_store::use(g_merged);
      r = Result::Restored;
      break;
  }
  dropFiles();
  settings_store::wipe(&g_current, sizeof(g_current));
  settings_store::wipe(&g_merged, sizeof(g_merged));
  return r;
}

const char *stateText() { return g_state; }

}  // namespace restore
