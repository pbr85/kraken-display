#include "nonce.h"

#include <nvs.h>
#include <nvs_flash.h>

#include "time_sync.h"

namespace nonce {
namespace {

constexpr const char *NAMESPACE = "kraken";
constexpr const char *KEY = "nonce_hw";
constexpr uint64_t RESERVE = 1000;

nvs_handle_t g_nvs = 0;
bool g_open = false;
uint64_t g_next = 0;
uint64_t g_ceiling = 0;
const char *g_err = "";
uint32_t g_flash_writes = 0;

bool store(uint64_t ceiling) {
  ++g_flash_writes;
  if (nvs_set_u64(g_nvs, KEY, ceiling) != ESP_OK ||
      nvs_commit(g_nvs) != ESP_OK) {
    g_err = "NVS write failed";
    return false;
  }
  return true;
}

}  // namespace

bool begin() {
  // The Arduino core has initialised NVS already; calling again is
  // idempotent. Until m31 this erased the partition when NVS had no free
  // page. It holds the settings now, so that is a failure to report, not one
  // to clear away.
  esp_err_t e = nvs_flash_init();
  if (e != ESP_OK) {
    g_err = "nvs_flash_init failed";
    return false;
  }
  if (nvs_open(NAMESPACE, NVS_READWRITE, &g_nvs) != ESP_OK) {
    g_err = "nvs_open failed";
    return false;
  }
  uint64_t hw = 0;
  e = nvs_get_u64(g_nvs, KEY, &hw);
  if (e != ESP_OK && e != ESP_ERR_NVS_NOT_FOUND) {
    g_err = "NVS read failed";
    return false;
  }
  g_next = hw + 1;
  g_ceiling = g_next + RESERVE;
  if (!store(g_ceiling)) {
    return false;
  }
  g_open = true;
  return true;
}

uint64_t next() {
  if (!g_open) {
    g_err = "nonce::begin() not called or failed";
    return 0;
  }
  uint64_t candidate = g_next;
  if (time_sync::source() == time_sync::Source::SNTP) {
    const int64_t ms = time_sync::epochMs();
    if (ms > 0 && static_cast<uint64_t>(ms) > candidate) {
      candidate = static_cast<uint64_t>(ms);
    }
  }
  if (candidate >= g_ceiling) {
    // Claim a new block, and refuse to issue if the claim cannot be
    // persisted: an unrecorded nonce is a reuse waiting to happen.
    const uint64_t ceiling = candidate + RESERVE;
    if (!store(ceiling)) {
      return 0;
    }
    g_ceiling = ceiling;
  }
  g_next = candidate + 1;
  return candidate;
}

bool readMark(uint64_t *mark) {
  nvs_handle_t h;
  if (nvs_open(NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
    return false;
  }
  const bool ok = nvs_get_u64(h, KEY, mark) == ESP_OK;
  nvs_close(h);
  return ok;
}

bool writeMark(uint64_t mark) {
  nvs_handle_t h;
  if (nvs_open(NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
    return false;
  }
  uint64_t back = 0;
  const bool ok = nvs_set_u64(h, KEY, mark) == ESP_OK && nvs_commit(h) == ESP_OK &&
                  nvs_get_u64(h, KEY, &back) == ESP_OK && back == mark;
  nvs_close(h);
  return ok;
}

uint64_t reservedCeiling() { return g_ceiling; }
uint32_t flashWrites() { return g_flash_writes; }

const char *lastError() { return g_err; }

}  // namespace nonce
