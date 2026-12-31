#include "settings_store.h"

#include <esp_rom_crc.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "nonce.h"

namespace settings_store {
namespace {

using config_store::Values;

constexpr const char *NAMESPACE = "settings";
// A test build can keep a record of its own beside the product's, so that it
// starts as an empty device and leaves the real settings alone.
#ifndef SETTINGS_KEY
#define SETTINGS_KEY "record"
#endif
constexpr const char *KEY = SETTINGS_KEY;
constexpr uint32_t MAGIC = 0x4B445331;  // "KDS1"
// 1: m31. 2: m33, alarm_wake (in what was padding) and NO_OUTPUT.
constexpr uint16_t VERSION = 2;

struct Record {
  uint32_t magic;
  uint16_t version;
  uint16_t size;  // of values
  Values values;
  uint32_t crc;  // over everything before it
};

// Values is stored as it lies in memory. Changing it changes the record:
// raise VERSION and convert the old one in load(), or every device in the
// field comes up as "damaged" after the update.
// The size alone does not notice a field that fits into the padding.
static_assert(sizeof(Values) == 836 && offsetof(Values, alarm_wake) == 833, "config_store::Values changed: see above");

const char *g_err = "";
bool g_present = false;

uint32_t crcOf(const Record &r) {
  return esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(&r), offsetof(Record, crc));
}

// On the heap and wiped: it holds the secrets, and at 850 bytes twice over
// it is too much for the loop task's stack in passing.
Record *newRecord() {
  Record *r = static_cast<Record *>(calloc(1, sizeof(Record)));
  if (r == nullptr) {
    g_err = "no memory for the settings";
  }
  return r;
}

void drop(Record *r) {
  if (r != nullptr) {
    wipe(r, sizeof(*r));
    free(r);
  }
}

bool terminated(const char *s, size_t cap) { return memchr(s, '\0', cap) != nullptr; }

// The checksum says the bytes are the ones written, not that they were
// sane. These bounds are what the rest of the firmware indexes with.
bool sane(const Values &v) {
  if (v.watch_count > config_store::MAX_WATCH || v.alarm_count > config_store::MAX_ALARMS || v.alarm_wake > 1 ||
      !terminated(v.wifi_ssid, sizeof(v.wifi_ssid)) || !terminated(v.wifi_pass, sizeof(v.wifi_pass)) ||
      !terminated(v.api_key, sizeof(v.api_key)) || !terminated(v.api_secret, sizeof(v.api_secret)) ||
      !terminated(v.fiat, sizeof(v.fiat)) || !terminated(v.timezone, sizeof(v.timezone))) {
    return false;
  }
  for (const auto &w : v.watch) {
    if (!terminated(w, sizeof(w))) {
      return false;
    }
  }
  for (const auto &a : v.alarms) {
    if (!terminated(a.pair, sizeof(a.pair)) || a.output > config_store::NO_OUTPUT) {
      return false;
    }
  }
  return true;
}

Load read(nvs_handle_t h, Record *r) {
  size_t n = 0;
  esp_err_t e = nvs_get_blob(h, KEY, nullptr, &n);
  if (e == ESP_ERR_NVS_NOT_FOUND) {
    return Load::Empty;
  }
  if (e != ESP_OK) {
    g_err = "the settings could not be read";
    return Load::Failed;
  }
  if (n != sizeof(Record)) {
    g_err = "the stored settings have the wrong size";
    return Load::Damaged;
  }
  if (nvs_get_blob(h, KEY, r, &n) != ESP_OK) {
    g_err = "the settings could not be read";
    return Load::Failed;
  }
  if (r->magic != MAGIC || r->crc != crcOf(*r)) {
    g_err = "the stored settings are damaged";
    return Load::Damaged;
  }
  if (r->version == 1 && r->size == sizeof(Values)) {
    // Converted in memory; the next save() writes it as the current version.
    r->version = VERSION;
    r->values.alarm_wake = 1;
  }
  if (r->version != VERSION || r->size != sizeof(Values)) {
    g_err = "the stored settings are from another firmware version";
    return Load::Damaged;
  }
  if (!sane(r->values)) {
    g_err = "the stored settings make no sense";
    return Load::Damaged;
  }
  return Load::Ok;
}

// Never erases: this partition holds the settings and the nonce mark. (The
// Arduino core does erase it at startup, before any of our code, if NVS
// reports no free page or a newer format. That then reads as Empty.)
bool ready() {
  if (nvs_flash_init() != ESP_OK) {
    g_err = "the settings memory did not start";
    return false;
  }
  return true;
}

}  // namespace

void wipe(void *p, uint32_t n) {
  volatile uint8_t *b = static_cast<volatile uint8_t *>(p);
  while (n-- > 0) {
    *b++ = 0;
  }
}

Load load(Values *out) {
  g_err = "";
  if (!ready()) {
    return Load::Failed;
  }
  nvs_handle_t h;
  const esp_err_t e = nvs_open(NAMESPACE, NVS_READONLY, &h);
  if (e == ESP_ERR_NVS_NOT_FOUND) {
    return Load::Empty;
  }
  if (e != ESP_OK) {
    g_err = "the settings memory did not open";
    return Load::Failed;
  }
  Record *r = newRecord();
  const Load res = r != nullptr ? read(h, r) : Load::Failed;
  if (res == Load::Ok) {
    *out = r->values;
    g_present = true;
  }
  drop(r);
  nvs_close(h);
  return res;
}

bool save(const Values &v) {
  g_err = "";
  if (!sane(v)) {
    g_err = "refused to store settings that make no sense";
    return false;
  }
  if (!ready()) {
    return false;
  }
  nvs_handle_t h;
  if (nvs_open(NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
    g_err = "the settings memory did not open";
    return false;
  }
  Record *w = newRecord();
  Record *r = newRecord();
  bool ok = w != nullptr && r != nullptr;
  if (ok) {
    w->magic = MAGIC;
    w->version = VERSION;
    w->size = sizeof(Values);
    memcpy(&w->values, &v, sizeof(Values));
    w->crc = crcOf(*w);
    ok = nvs_set_blob(h, KEY, w, sizeof(*w)) == ESP_OK && nvs_commit(h) == ESP_OK;
    if (!ok) {
      g_err = "the settings could not be written";
    } else if (read(h, r) != Load::Ok || memcmp(w, r, sizeof(*w)) != 0) {
      g_err = "the settings did not read back as written";
      ok = false;
    }
  }
  drop(w);
  drop(r);
  nvs_close(h);
  g_present = g_present || ok;
  return ok;
}

bool eraseEverything() {
  g_err = "";
  uint64_t mark = 0;
  const bool had = ready() && nonce::readMark(&mark);
  // The whole partition: a deleted NVS entry stays readable in flash until
  // its page is reused.
  if (nvs_flash_deinit() != ESP_OK || nvs_flash_erase() != ESP_OK || nvs_flash_init() != ESP_OK) {
    g_err = "the settings memory could not be erased";
    return false;
  }
  g_present = false;
  if (had && !nonce::writeMark(mark)) {
    g_err = "erased, but the nonce mark was not kept";
    return false;
  }
  return true;
}

bool present() { return g_present; }
const char *lastError() { return g_err; }

}  // namespace settings_store
