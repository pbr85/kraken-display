// Included by LVGL through LV_ASSERT_CUSTOM_INCLUDE (lv_conf.h).
// The default handler is `while(1);`, a silent spin that looks exactly like a
// dead board. Restart instead.

#pragma once

#include <esp_system.h>

#define LV_ASSERT_HANDLER do { esp_restart(); } while(0);
