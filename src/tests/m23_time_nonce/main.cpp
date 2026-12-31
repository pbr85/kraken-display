// m23 — time and nonce.
//
// Two things, and the second is why the first exists:
//
//  1. A trustworthy wall clock: seeded from the RTC when the RTC can be
//     believed, corrected by SNTP once WiFi is up, written back to the RTC.
//  2. A Kraken nonce that never goes backwards — across a reset, and across a
//     real power cut with no RTC backup fitted. See drivers/nonce.h for why
//     the clock cannot be the source on this board.
//
// The cross-boot check is the test's own: it keeps the last nonce it issued
// in NVS under a separate key, and on every boot asserts that the first new
// nonce exceeds it. So a regression shows up as a FAIL on the next boot, not
// as a mysterious EAPI:Invalid nonce from Kraken a week later.
//
// The boot counter lives in RTC_NOINIT memory, which a reset preserves and a
// power cut wipes — the same trick m11 and m15 used — so the log says which
// of the two just happened without anyone having to remember.

#include <Arduino.h>
#include <esp_log.h>
#include <esp_system.h>
#include <nvs.h>
#include <time.h>

#include "drivers/config_store.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/net_wifi.h"
#include "drivers/nonce.h"
#include "drivers/rtc_pcf85063.h"
#include "drivers/sdcard.h"
#include "drivers/time_sync.h"

namespace {

constexpr uint32_t BOOT_MAGIC = 0x6D323300;  // "m23\0"
RTC_NOINIT_ATTR uint32_t g_boot_magic;
RTC_NOINIT_ATTR uint32_t g_boot_count;

bool g_ok = true;
uint64_t g_first_nonce = 0;
uint64_t g_prev_boot_last = 0;
bool g_had_prev = false;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

const char *sourceName(time_sync::Source s) {
  switch (s) {
    case time_sync::Source::RTC: return "RTC";
    case time_sync::Source::SNTP: return "SNTP";
    default: return "none — time unknown";
  }
}

void printClock(const char *label) {
  const time_t now = time(nullptr);
  struct tm t;
  gmtime_r(&now, &t);
  char buf[40];
  strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S UTC", &t);
  Serial.printf("  %-14s %s  (source: %s)\n", label, buf,
                sourceName(time_sync::source()));
}

void printRtc(const char *label) {
  rtc::DateTime dt;
  char buf[40];
  if (!rtc::read(&dt)) {
    Serial.printf("  %-14s read failed\n", label);
    return;
  }
  Serial.printf("  %-14s %s  OS flag %s\n", label,
                rtc::format(dt, buf, sizeof(buf)),
                rtc::oscillatorStopped() ? "SET (stopped)" : "clear");
}

// The test's own record of the last nonce it handed out, so the next boot
// can check it was not beaten. Separate namespace: the driver's key is the
// driver's.
bool loadPrevLast() {
  nvs_handle_t h;
  if (nvs_open("m23", NVS_READWRITE, &h) != ESP_OK) {
    return false;
  }
  const esp_err_t e = nvs_get_u64(h, "last", &g_prev_boot_last);
  nvs_close(h);
  return e == ESP_OK;
}

void storeLast(uint64_t v) {
  nvs_handle_t h;
  if (nvs_open("m23", NVS_READWRITE, &h) == ESP_OK) {
    nvs_set_u64(h, "last", v);
    nvs_commit(h);
    nvs_close(h);
  }
}

// Issues n nonces and checks they climb. Returns the last one.
uint64_t issueAndCheck(const char *label, int n) {
  uint64_t last = 0;
  bool ok = true;
  for (int i = 0; i < n; ++i) {
    const uint64_t v = nonce::next();
    if (v == 0 || v <= last) {
      ok = false;
    }
    if (i == 0 || i == n - 1) {
      Serial.printf("  %-14s %s%llu\n", i == 0 ? label : "", i == 0 ? "" : "... ",
                    static_cast<unsigned long long>(v));
    }
    last = v;
  }
  if (!ok) {
    fail("nonce did not strictly increase, or returned 0");
  }
  return last;
}

// WiFi credentials come from the card (m22).
bool bringUpWifi() {
  // The SD_CS hazard: no expander writes while the card is mounted. Nothing
  // below touches the expander, and the card is released before WiFi so a
  // later peripheral cannot trip over it either.
  const bool card = sdcard::begin();
  const bool loaded = card && config_store::load();
  sdcard::end();
  if (!loaded) {
    fail(card ? config_store::lastError() : sdcard::lastError());
    return false;
  }
  if (!config_store::haveWifi()) {
    fail("no wifi_ssid in /kraken.conf");
    return false;
  }
  net_wifi::Config w;
  w.ssid = config_store::values().wifi_ssid;
  w.password = config_store::values().wifi_pass;
  if (!net_wifi::begin(w)) {
    fail(net_wifi::lastError());
    return false;
  }
  Serial.printf("  wifi           %s, %d dBm\n", net_wifi::ipAddress(),
                net_wifi::rssiDbm());
  return true;
}

void run() {
  const bool reset_not_powercut = (g_boot_magic == BOOT_MAGIC);
  if (!reset_not_powercut) {
    g_boot_magic = BOOT_MAGIC;
    g_boot_count = 0;
  }
  ++g_boot_count;

  Serial.println();
  Serial.println("=== waveshare_touch43b — m23 time and nonce ===");
  Serial.printf("  boot           #%u since power-on, reset reason %d, %s\n",
                static_cast<unsigned>(g_boot_count),
                static_cast<int>(esp_reset_reason()),
                reset_not_powercut ? "RTC RAM survived (a reset)"
                                   : "RTC RAM lost (power-on)");

  if (!i2c_bus::begin() || !ch422g::begin() || !rtc::begin()) {
    fail("bus, expander or RTC bring-up failed");
    return;
  }

  Serial.println();
  Serial.println("-- before network --");
  printRtc("rtc chip");
  time_sync::seedFromRtc();
  if (!time_sync::timeKnown()) {
    Serial.printf("  rtc verdict    not believed: %s\n", time_sync::lastError());
  }
  printClock("system clock");

  if (!nonce::begin()) {
    fail(nonce::lastError());
    return;
  }
  if (nonce::lastError()[0] != '\0') {
    Serial.printf("  nonce note     %s\n", nonce::lastError());
  }
  g_had_prev = loadPrevLast();
  Serial.printf("  nvs ceiling    %llu\n",
                static_cast<unsigned long long>(nonce::reservedCeiling()));
  if (g_had_prev) {
    Serial.printf("  prev boot last %llu\n",
                  static_cast<unsigned long long>(g_prev_boot_last));
  } else {
    Serial.println("  prev boot last (none — first run on this NVS)");
  }

  g_first_nonce = nonce::next();
  Serial.printf("  first nonce    %llu\n",
                static_cast<unsigned long long>(g_first_nonce));
  if (g_had_prev && g_first_nonce <= g_prev_boot_last) {
    fail("NONCE WENT BACKWARDS across the boot — Kraken would lock the key");
  } else if (g_had_prev) {
    Serial.println("  cross-boot     ok — above the previous boot's last");
  }
  uint64_t last = issueAndCheck("clockless x5", 5);
  storeLast(last);

  Serial.println();
  Serial.println("-- network --");
  if (!bringUpWifi()) {
    return;
  }
  const int64_t before_ms = time_sync::epochMs();
  if (!time_sync::syncSntp(15000)) {
    fail(time_sync::lastError());
    return;
  }
  const int64_t after_ms = time_sync::epochMs();
  printClock("sntp");
  if (before_ms > 0) {
    Serial.printf("  rtc was off by %lld ms\n",
                  static_cast<long long>(after_ms - before_ms));
  } else {
    Serial.println("  rtc was off by (unknown — clock was unset before sync)");
  }
  if (time_sync::lastError()[0] != '\0') {
    fail(time_sync::lastError());
  }
  printRtc("rtc after set");
  if (rtc::oscillatorStopped()) {
    fail("OS flag still set after writing the RTC");
  }

  Serial.println();
  Serial.println("-- nonce with a synced clock --");
  last = issueAndCheck("synced x5", 5);
  const int64_t now_ms = time_sync::epochMs();
  Serial.printf("  vs epoch ms    %lld  (nonce - epoch = %lld)\n",
                static_cast<long long>(now_ms),
                static_cast<long long>(static_cast<int64_t>(last) - now_ms));
  if (last < static_cast<uint64_t>(now_ms) - 5000) {
    fail("synced nonce did not jump to the clock");
  }
  storeLast(last);
  Serial.printf("  nvs ceiling    %llu\n",
                static_cast<unsigned long long>(nonce::reservedCeiling()));

  Serial.println();
  Serial.printf("  RESULT: %s\n", g_ok ? "ok" : "see FAIL above");
  Serial.println("  Now reset (K1) and, separately, pull power. The next");
  Serial.println("  boot checks its first nonce against this one's last.");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  // Never block on the USB-CDC. The default 100 ms TX timeout applies to
  // every write while a host is "connected" (DTR held) but not reading — a
  // serial monitor opened and closed without dropping DTR leaves exactly
  // that state — and the 10 s report then stalled the loop for ~9 s of
  // every 10: the clock "ticked every ten seconds". Found 2026-09-06 after
  // a day of chasing it in the display path; SPEC, m27/m28.
  Serial.setTxTimeoutMs(0);
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  delay(200);
  esp_log_level_set("*", ESP_LOG_NONE);
  run();
}

void loop() {
  static uint32_t last = 0;
  if (millis() - last >= 20000) {
    last = millis();
    // Drift: how far the RTC and the system clock have walked apart. Both
    // were set from the same SNTP instant, so this is the RTC crystal vs the
    // MCU's clock — should stay within a second or two per hour.
    rtc::DateTime dt;
    char buf[40];
    const bool have = rtc::read(&dt);
    const time_t now = time(nullptr);
    struct tm t;
    gmtime_r(&now, &t);
    char sys[40];
    strftime(sys, sizeof(sys), "%H:%M:%S", &t);
    Serial.printf("  [alive] sys %s  rtc %s  %s  nonce ceiling %llu\n", sys,
                  have ? rtc::format(dt, buf, sizeof(buf)) : "?",
                  g_ok ? "ok" : "FAIL",
                  static_cast<unsigned long long>(nonce::reservedCeiling()));
  }
  delay(50);
}
