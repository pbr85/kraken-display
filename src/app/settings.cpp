#include "settings.h"

#include <new>

#include "drivers/settings_store.h"

namespace settings {
namespace {
const char *g_err = "";
}

bool changeRaw(void (*f)(config_store::Values &, void *), void *arg) {
  // A build that takes its configuration from the card (m27, m29) has no
  // record, and must not turn the card's settings into one in passing.
  if (!settings_store::present()) {
    g_err = "no settings stored on this device";
    return false;
  }
  config_store::Values *v = new (std::nothrow) config_store::Values(config_store::values());
  if (v == nullptr) {
    g_err = "no memory";
    return false;
  }
  f(*v, arg);
  const bool ok = settings_store::save(*v);
  if (ok) {
    config_store::update(*v);
  }
  g_err = ok ? "" : settings_store::lastError();
  settings_store::wipe(v, sizeof(*v));
  delete v;
  return ok;
}

const char *lastError() { return g_err; }

}  // namespace settings
