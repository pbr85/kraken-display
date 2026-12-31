// Settings from the card into the device: reading /kraken-backup.conf and a
// hand-written /kraken.conf (with the /alarms.conf beside it), showing what is in it, and storing it once a
// person has confirmed. The card is only ever read.
//
// Two ways in: a device without settings has nothing else to do at boot, and
// a configured one gets here from the Settings tab, with a way back.

#pragma once

#include "drivers/config_store.h"

namespace restore {

// What the file means for this device. A file without WiFi or without a
// Kraken key keeps the ones the device has. False with a reason for the
// glass if the result could not work.
bool merge(const config_store::Values &file, const config_store::Values &current, config_store::Values *out,
           const char **why);

// Builds and loads the screen and reads the card. `current` is null on a
// device without settings. `notice` explains
// why the device is here, or is null. LVGL must be up.
void begin(const config_store::Values *current, const char *notice);

enum class Result : uint8_t { Waiting, Restored, Cancelled };

// Call in a loop beside lvgl_port::handler(). Restored: stored in flash,
// read back, and in use (config_store::values()). The screen stays loaded
// until another one is.
Result step();

// One line for the serial log, never a value.
const char *stateText();

}  // namespace restore
