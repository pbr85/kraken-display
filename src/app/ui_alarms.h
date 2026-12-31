// The Alarms tab and its pages: the list, a new or changed alarm (pair, then
// level), the history. SPEC, "Setup without the card", m33.

#pragma once

#include <lvgl.h>

namespace ui_alarms {

void build(lv_obj_t *tab);
void refresh();

// The pair of the alarm being entered, or "": it needs a price although
// nothing else asks for it yet.
const char *draftPair();

}  // namespace ui_alarms
