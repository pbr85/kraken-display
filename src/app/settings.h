// Changing a setting on the glass: store first, then use. Until the record
// is in flash and read back, nothing changes, so what the display does is
// always what it will do after the next start.
//
// UI task only. WiFi and Kraken key are not changed here (setup_check,
// restore: both end in a restart).

#pragma once

#include "drivers/config_store.h"

namespace settings {

// `f` edits a copy of the settings. False with lastError() if they could not
// be stored; then the old ones stay in use.
bool changeRaw(void (*f)(config_store::Values &, void *), void *arg);

template <typename F>
bool change(F f) {
  return changeRaw([](config_store::Values &v, void *a) { (*static_cast<F *>(a))(v); }, &f);
}

const char *lastError();

}  // namespace settings
