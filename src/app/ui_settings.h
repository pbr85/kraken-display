// The Settings tab and its pages. Everything that needs the radio or the
// card before the feeds run - phone setup, restore, erase - is asked for
// here and done by main.cpp after a restart.

#pragma once

#include <lvgl.h>

#include "kit.h"

namespace ui_settings {

struct Device {
  void (*phone)();
  void (*restore)();
  void (*erase)();
};

void build(lv_obj_t *tab);
void refresh();
// Without this call those three do nothing (m27, m29).
void setDevice(const Device &d);

// The page that searches Kraken's pairs. `picked` is called with the choice
// and opens the next page or closes this one; `back` is where Back leads.
void pickPair(const char *title, void (*picked)(const char *pair), kit::Build back);

}  // namespace ui_settings
