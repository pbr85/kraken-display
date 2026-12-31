// The boot screen: something to look at while the stack comes up.
//
// A price line draws itself across the stage — a synthetic curve, the same
// every boot, because the real history is not here yet — under the title,
// with the bring-up stages as a row of dots that turn from grey to accent
// (running) to green (done) or red (failed, with the reason), and a
// progress bar. When the sockets are live, finish() cross-fades to the
// UI's screen. Without WiFi credentials the screen shows the red stage and
// finishes anyway after the timeout: the device is usable on public data.
//
// It is its own LVGL screen, deleted after the fade. Nothing here survives
// into the product loop.

#pragma once

#include <stdint.h>

namespace boot {

enum class Stage : uint8_t { Settings, Display, Wifi, Time, History, Market, Account, Count };
enum class State : uint8_t { Pending, Running, Ok, Failed, Skipped };

// Creates and loads the boot screen. LVGL must be up.
void begin(const char *build);

// Updates a stage; detail may be nullptr. Safe to call before begin() (ignored).
void stage(Stage s, State st, const char *detail);

// Cross-fades to `ui_screen` and deletes the boot screen.
void finish(void *ui_screen);

bool active();

}  // namespace boot
