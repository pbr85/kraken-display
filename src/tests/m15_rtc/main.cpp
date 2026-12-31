// m15 — PCF85063A real-time clock.
//
// Three things to establish:
//
//  1. The chip works: BCD round-trips exactly, and it is in 24-hour mode. The
//     round-trip deliberately uses hour 13, which cannot survive 12-hour mode.
//  2. It actually ticks. A clock that reads back what you wrote but never
//     advances would pass a naive round-trip test.
//  3. The battery backup on the schematic (VDD Schottky-OR'd from 3V3 and the
//     Li cell, D15/D16) is real. That needs a power cut, and needs telling a
//     power cut apart from an MCU reset. esp_reset_reason() == ESP_RST_POWERON
//     answers that authoritatively and, unlike a marker in RAM, no later run
//     can consume it. Pair it with the RTC's own battery-backed RAM byte and
//     its OS flag, both latched at boot before this firmware writes anything,
//     and the verdict is unambiguous.

#include <Arduino.h>
#include <esp_log.h>
#include <esp_system.h>

#include "board_pins.h"
#include "drivers/i2c_bus.h"
#include "drivers/rtc_pcf85063.h"

namespace {

bool g_ok = true;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

// Kept in the RTC's own battery-backed RAM byte.
constexpr uint8_t RTC_MARKER = 0xA5;

// Cross-check only: lost on a power cut, kept across a reset. The verdict
// does NOT rest on this — see below.
constexpr uint32_t SRAM_MAGIC = 0x15C10CC1;
RTC_NOINIT_ATTR uint32_t g_sram_magic;

// The state of the world at boot, BEFORE this firmware has written anything.
//
// Latching matters: the first run sets the time and rewrites the marker, so
// by the second run everything looks pristine again and the verdict silently
// turns into "nothing to report". That is exactly what happened on the first
// attempt at this measurement — the one run that could answer the question
// printed before anyone was attached, and every run after it overwrote the
// evidence. Capture once, report forever.
struct BootState {
  bool captured;
  bool power_on;      // esp_reset_reason(), which no later run can consume
  bool sram_kept;
  bool os_stopped;
  bool marker_ok;
  uint8_t marker;
  rtc::DateTime time;
};
BootState g_boot = {};

void captureBootState() {
  if (g_boot.captured) {
    return;
  }
  g_boot.power_on = esp_reset_reason() == ESP_RST_POWERON;
  g_boot.sram_kept = g_sram_magic == SRAM_MAGIC;
  g_boot.os_stopped = rtc::oscillatorStopped();
  g_boot.marker_ok = rtc::readRam(&g_boot.marker);
  rtc::read(&g_boot.time);
  g_boot.captured = true;
}

void run() {
  g_ok = true;
  Serial.println();
  Serial.println("=== waveshare_touch43b — m15 PCF85063A RTC ===");

  if (!i2c_bus::begin()) {
    fail("i2c_bus::begin() failed");
    return;
  }
  if (!rtc::begin()) {
    fail("rtc::begin() failed — no answer at 0x51");
    return;
  }

  captureBootState();

  rtc::DateTime now = {};
  char buf[24];
  if (!rtc::read(&now)) {
    fail("could not read the time");
    return;
  }
  Serial.printf("time now      : %s (weekday %u)\n",
                rtc::format(now, buf, sizeof(buf)), now.weekday);
  Serial.println("--- state as found at boot, before anything was written ---");
  Serial.printf("  reset       : %s\n", g_boot.power_on ? "POWER-ON" : "warm");
  Serial.printf("  time        : %s\n",
                rtc::format(g_boot.time, buf, sizeof(buf)));
  Serial.printf("  OS flag     : %s\n",
                g_boot.os_stopped
                    ? "SET — the oscillator stopped, time was not valid"
                    : "clear — time was trustworthy");
  Serial.printf("  RTC RAM     : %s0x%02x (marker is 0x%02x)\n",
                g_boot.marker_ok ? "" : "(read failed) ", g_boot.marker,
                RTC_MARKER);
  Serial.printf("  MCU RTC RAM : %s\n",
                g_boot.sram_kept ? "kept" : "lost");

  const bool power_was_lost = g_boot.power_on;
  const bool os_stopped = g_boot.os_stopped;
  const uint8_t marker = g_boot.marker;

  // --- battery backup verdict ---------------------------------------------
  Serial.println();
  Serial.println("-- battery backup --");
  if (!power_was_lost) {
    Serial.println("  This boot was not a power-on, so it says nothing yet.");
    Serial.println("  Pull the power and let it run again.");
  } else if (marker == RTC_MARKER && !os_stopped) {
    Serial.println("  This was a POWER-ON, and the RTC still held its marker");
    Serial.println("  with the oscillator flag clear.");
    Serial.println("  => battery backup WORKS: a cell is fitted and D15/D16 do");
    Serial.println("     their job.");
  } else if (marker == RTC_MARKER && os_stopped) {
    Serial.println("  This was a power-on. The RAM byte survived but the");
    Serial.println("  oscillator stopped, so the RAM held its charge longer");
    Serial.println("  than the crystal kept running — a dip, not real backup.");
  } else {
    Serial.println("  This was a power-on and the RTC lost its state with it.");
    Serial.println("  => NO battery backup in effect. Either no cell is fitted");
    Serial.println("     or SW1 is off. The clock will need setting at boot.");
  }

  // --- round-trip ----------------------------------------------------------
  Serial.println();
  Serial.println("-- BCD round-trip and 24-hour mode --");
  rtc::DateTime set = {};
  set.year = 2026;
  set.month = 9;
  set.day = 5;
  set.weekday = 6;  // Saturday
  set.hour = 13;    // impossible to represent in 12-hour mode
  set.minute = 45;
  set.second = 30;
  if (!rtc::write(set)) {
    fail("could not set the time");
    return;
  }
  rtc::DateTime back = {};
  if (!rtc::read(&back)) {
    fail("could not read the time back");
    return;
  }
  Serial.printf("  wrote %s\n", rtc::format(set, buf, sizeof(buf)));
  Serial.printf("  read  %s\n", rtc::format(back, buf, sizeof(buf)));
  // Seconds may already have advanced by one; everything else must match.
  const bool same = back.year == set.year && back.month == set.month &&
                    back.day == set.day && back.weekday == set.weekday &&
                    back.hour == set.hour && back.minute == set.minute &&
                    back.second >= set.second && back.second <= set.second + 1;
  if (!same) {
    fail("the time did not survive the round-trip");
  } else {
    Serial.println("  => BCD encoding and 24-hour mode confirmed (hour 13 came");
    Serial.println("     back intact, which 12-hour mode could not do)");
  }
  if (rtc::oscillatorStopped()) {
    fail("OS flag still set after writing the time");
  }

  // --- does it actually tick? ---------------------------------------------
  Serial.println();
  Serial.println("-- ticking --");
  rtc::DateTime t0 = {}, t1 = {};
  rtc::read(&t0);
  delay(4000);
  rtc::read(&t1);
  const int delta = (t1.minute * 60 + t1.second) - (t0.minute * 60 + t0.second);
  Serial.printf("  %02u:%02u -> %02u:%02u  (%d s over a 4 s wait)\n", t0.minute,
                t0.second, t1.minute, t1.second, delta);
  if (delta < 3 || delta > 5) {
    fail("the clock is not advancing at one second per second");
  }

  // Leave the markers behind for the next boot to judge.
  if (!rtc::writeRam(RTC_MARKER)) {
    fail("could not write the RTC RAM byte");
  }
  g_sram_magic = SRAM_MAGIC;

  Serial.println();
  Serial.println(g_ok ? "RESULT: PASS" : "RESULT: FAIL — see above");
  Serial.println("(pull the power and let it run again to test the backup)");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  delay(200);
  esp_log_level_set("*", ESP_LOG_NONE);
  run();
}

void loop() {
  // Reprint rather than fall silent: a report printed once at boot is a report
  // nobody sees.
  delay(15000);
  run();
}
