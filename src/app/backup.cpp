#include "backup.h"

#include <errno.h>
#include <initializer_list>
#include <new>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "drivers/config_store.h"
#include "drivers/sdcard.h"
#include "drivers/settings_store.h"
#include "drivers/time_sync.h"

namespace backup {
namespace {

constexpr const char *TMP = "/sd/kraken-backup.tmp";
constexpr const char *OLD = "/sd/kraken-backup.old";
const char *g_err = "";

bool writeFile(const config_store::Values &v, bool secrets) {
  FILE *f = fopen(TMP, "w");
  if (f == nullptr) {
    g_err = "The card does not accept a new file. Is it full or write-protected?";
    return false;
  }
  char when[32] = "an unknown time";
  if (time_sync::timeKnown()) {
    const time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M", &t);
  }
  fprintf(f, "# Kraken display, backup of %s\n# %s\n", when,
          secrets ? "WITH the WiFi password and the Kraken key, in plain text."
                  : "Without WiFi and Kraken key: a restore keeps the ones on the display.");
  bool ok = config_store::write(f, v, secrets);
  ok = fflush(f) == 0 && ok;
  ok = fsync(fileno(f)) == 0 && ok;
  ok = fclose(f) == 0 && ok;
  if (!ok) {
    g_err = "The card stopped accepting data. Is it full?";
  }
  return ok;
}

// What the file must say when it is read again.
void expected(config_store::Values *v, bool secrets) {
  if (!secrets) {
    memset(v->wifi_ssid, 0, sizeof(v->wifi_ssid));
    memset(v->wifi_pass, 0, sizeof(v->wifi_pass));
    memset(v->api_key, 0, sizeof(v->api_key));
    memset(v->api_secret, 0, sizeof(v->api_secret));
  }
}

bool replace() {
  unlink(OLD);  // FAT does not rename onto an existing file
  const bool had = rename(PATH, OLD) == 0;
  if (!had && errno != ENOENT) {
    g_err = "The previous backup could not be moved aside.";
    return false;
  }
  if (rename(TMP, PATH) != 0) {
    if (had) {
      rename(OLD, PATH);
    }
    g_err = "The new backup could not be put in place.";
    return false;
  }
  return true;
}

}  // namespace

bool run(bool secrets) {
  g_err = "";
  config_store::Values *want = new (std::nothrow) config_store::Values(config_store::values());
  config_store::Values *got = new (std::nothrow) config_store::Values();
  bool ok = want != nullptr && got != nullptr;
  if (!ok) {
    g_err = "No memory for the backup.";
  } else if (!sdcard::begin()) {
    g_err = "No microSD card answered. Is one inserted, and FAT-formatted?";
    ok = false;
  } else {
    expected(want, secrets);
    ok = writeFile(*want, secrets);
    if (ok && (!config_store::parse(TMP, got, nullptr) || !config_store::same(*want, *got))) {
      g_err = "The file did not read back as written.";
      ok = false;
    }
    ok = ok && replace();
    if (!ok) {
      unlink(TMP);  // it may hold the key
    }
    sdcard::end();
  }
  for (config_store::Values *v : {want, got}) {
    if (v != nullptr) {
      settings_store::wipe(v, sizeof(*v));
      delete v;
    }
  }
  return ok;
}

const char *lastError() { return g_err; }

}  // namespace backup
