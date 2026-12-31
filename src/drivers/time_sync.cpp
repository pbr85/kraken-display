#include "time_sync.h"

#include <Arduino.h>
#include <esp_sntp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "rtc_pcf85063.h"

namespace time_sync {
namespace {

Source g_source = Source::NONE;
volatile bool g_synced = false;
// A sync that pollSntp() has not completed yet (source, RTC write).
bool g_pending = false;
const char *g_err = "";
// esp_sntp_setservername keeps the pointer, so the name must outlive the call.
char g_server[64] = "pool.ntp.org";

// Anything before this is not a real time. The PCF85063 resets to
// 2000-01-01, and a clock that says 2000 is more dangerous than one that
// admits it does not know.
constexpr time_t PLAUSIBLE_AFTER = 1600000000;  // 2020-09-13

void onSync(struct timeval *) { g_synced = true; }

// Civil date -> UTC epoch, independent of the process TZ (mktime is not).
time_t civilToEpoch(int y, int mo, int d, int hh, int mm, int ss) {
  y -= mo <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const long days = era * 146097L + static_cast<long>(doe) - 719468L;
  return static_cast<time_t>(days * 86400L + hh * 3600 + mm * 60 + ss);
}

}  // namespace

Source seedFromRtc() {
  if (rtc::oscillatorStopped()) {
    g_err = "RTC oscillator stopped — its time is meaningless";
    return Source::NONE;
  }
  rtc::DateTime dt;
  if (!rtc::read(&dt)) {
    g_err = "RTC read failed";
    return Source::NONE;
  }
  const time_t epoch = civilToEpoch(dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
  if (epoch < PLAUSIBLE_AFTER) {
    g_err = "RTC time is before 2020 — not believed";
    return Source::NONE;
  }
  struct timeval tv;
  tv.tv_sec = epoch;
  tv.tv_usec = 0;
  settimeofday(&tv, nullptr);
  g_source = Source::RTC;
  g_err = "";
  return g_source;
}

void (*g_wait)() = nullptr;

void setWaitHook(void (*fn)()) { g_wait = fn; }

void startSntp(const char *server) {
  if (server != nullptr) {
    strncpy(g_server, server, sizeof(g_server) - 1);
    g_server[sizeof(g_server) - 1] = '\0';
  }
  g_synced = false;
  g_pending = true;
  esp_sntp_stop();
  esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
  esp_sntp_setservername(0, g_server);
  esp_sntp_set_time_sync_notification_cb(onSync);
  esp_sntp_init();
}

bool syncSntp(uint32_t timeout_ms, const char *server) {
  startSntp(server);

  const uint32_t deadline = millis() + timeout_ms;
  while (!g_synced && millis() < deadline) {
    if (g_wait != nullptr) {
      g_wait();
    } else {
      delay(50);
    }
  }
  if (!g_synced) {
    // The client keeps running: a caller that polls pollSntp() afterwards
    // still gets the late sync.
    g_err = "SNTP: no response before timeout";
    return false;
  }
  return pollSntp();
}

bool pollSntp() {
  if (!g_synced) {
    return false;
  }
  if (!g_pending) {
    return true;
  }
  g_pending = false;
  g_source = Source::SNTP;
  g_err = "";

  // Write the RTC now. This is the only place its time is set, and so the
  // only place its OS flag is cleared — deliberately, because a clear flag
  // is the chip's promise that the time is good.
  const time_t now = time(nullptr);
  struct tm t;
  gmtime_r(&now, &t);
  rtc::DateTime dt;
  dt.year = static_cast<uint16_t>(t.tm_year + 1900);
  dt.month = static_cast<uint8_t>(t.tm_mon + 1);
  dt.day = static_cast<uint8_t>(t.tm_mday);
  dt.weekday = static_cast<uint8_t>(t.tm_wday);
  dt.hour = static_cast<uint8_t>(t.tm_hour);
  dt.minute = static_cast<uint8_t>(t.tm_min);
  dt.second = static_cast<uint8_t>(t.tm_sec);
  if (!rtc::write(dt)) {
    // The sync itself succeeded; say so, but record that the RTC did not
    // take it, or the next boot will look like a power cut.
    g_err = "SNTP ok, but writing the RTC failed";
  }
  return true;
}

Source source() { return g_source; }

bool timeKnown() { return g_source != Source::NONE; }

int64_t epochMs() {
  if (!timeKnown()) {
    return 0;
  }
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

namespace {
// No zoneinfo database on the ESP32: the names people write map to POSIX
// rules here. Anything not listed is assumed to already be a rule.
struct Z { const char *name; const char *rule; };
const Z ZONES[] = {
    {"Europe/Berlin", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Vienna", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Zurich", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Amsterdam", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/Paris", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Europe/London", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Europe/Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"},
    {"Europe/Helsinki", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"America/New_York", "EST5EDT,M3.2.0,M11.1.0"},
    {"America/Los_Angeles", "PST8PDT,M3.2.0,M11.1.0"},
    {"Asia/Tokyo", "JST-9"},
    {"UTC", "UTC0"},
};
}  // namespace

const char *zoneName(size_t i) { return i < sizeof(ZONES) / sizeof(ZONES[0]) ? ZONES[i].name : nullptr; }

const char *zoneRule(const char *name) {
  for (const Z &z : ZONES) {
    if (strcmp(z.name, name) == 0) {
      return z.rule;
    }
  }
  return nullptr;
}

void setZone(const char *name_or_rule) {
  const char *rule = zoneRule(name_or_rule);
  setenv("TZ", rule != nullptr ? rule : name_or_rule, 1);
  tzset();
}

const char *lastError() { return g_err; }

}  // namespace time_sync
