// What the screens are built from: colours, labels, buttons, and pages - a
// full-screen view over the tabs with a title and a way back. One page at a
// time, built when it opens and gone when it closes. UI task only.

#pragma once

#include <lvgl.h>
#include <stddef.h>
#include <stdint.h>

namespace kit {

constexpr lv_color_t kBg = LV_COLOR_MAKE(0x10, 0x18, 0x28);
constexpr lv_color_t kText = LV_COLOR_MAKE(0xE6, 0xED, 0xF3);
constexpr lv_color_t kMuted = LV_COLOR_MAKE(0x9F, 0xB3, 0xC8);
constexpr lv_color_t kAccent = LV_COLOR_MAKE(0x4C, 0xC9, 0xF0);
constexpr lv_color_t kUp = LV_COLOR_MAKE(0x3D, 0xD5, 0x8A);
constexpr lv_color_t kDown = LV_COLOR_MAKE(0xF2, 0x5F, 0x5C);
constexpr lv_color_t kLine = LV_COLOR_MAKE(0x3B, 0x49, 0x5C);
constexpr lv_color_t kTile = LV_COLOR_MAKE(0x1A, 0x25, 0x38);
constexpr lv_color_t kPicked = LV_COLOR_MAKE(0x1F, 0x4E, 0x63);
constexpr lv_color_t kButton = LV_COLOR_MAKE(0x2A, 0x3B, 0x5C);
constexpr lv_color_t kGreen = LV_COLOR_MAKE(0x2E, 0x7D, 0x32);
constexpr lv_color_t kRed = LV_COLOR_MAKE(0xB4, 0x23, 0x18);
constexpr lv_color_t kTeal = LV_COLOR_MAKE(0x1F, 0x6F, 0x8B);

// The status strip and an alarm's banner; nothing to tap goes under it.
constexpr int BANNER_Y = 436;

// A price as people write it: two decimals, more only for tiny ones.
void fmtPrice(char *out, size_t n, double v);

// Rewrites a label only if its text changed: setting it redraws it.
void setText(lv_obj_t *label, const char *text);
void show(lv_obj_t *obj, bool visible);

// A bare rectangle: no padding, border or scrolling.
lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h);
// One line, cut off with dots if it is too long. w = 0: as wide as the text.
lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, const lv_font_t *font, lv_color_t color, const char *text);
// A paragraph that wraps.
lv_obj_t *text(lv_obj_t *parent, int x, int y, int w, const lv_font_t *font, lv_color_t color, const char *text);
lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t color, const char *text, lv_event_cb_t cb,
                 int arg = 0);
void setButton(lv_obj_t *button, lv_color_t color, const char *text);
int arg(lv_event_t *e);  // the `arg` of the button that was tapped
// Marks a button as the chosen one of several.
void pick(lv_obj_t *button, bool on);
lv_obj_t *keys(lv_obj_t *parent, int x, int y, int w, int h, const char *const *map, lv_event_cb_t cb);
// A list that scrolls up and down only.
lv_obj_t *list(lv_obj_t *parent, int y, int h);

// Once, with the screen that has the tabs and the banner that stays on top.
void begin(lv_obj_t *screen, lv_obj_t *banner);

using Build = void (*)();
// Opens the page `build` makes, in place of the current one; null goes back
// to the tabs. Takes effect after the running event, so a button may close
// the page it is on.
void go(Build build);
bool pageOpen();

// Called by a Build. `tick` runs about once a second while the page is open.
// `full` covers the status line too.
lv_obj_t *page(const char *title, Build back, bool full = false, void (*tick)() = nullptr);
// Small text at the right end of the title bar; valid while the page is.
lv_obj_t *pageNote(lv_color_t color, const char *text);
void tick();

// Something went wrong: over everything, until OK is tapped. Copied.
void problem(const char *title, const char *text);

// Dark: the next touch only wakes, it does not press what is under it.
void shield(bool on);

}  // namespace kit
