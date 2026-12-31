// The configuration in use, and the `key = value` file format it is loaded
// from and backed up to. Since m31 the settings live in flash
// (settings_store); a file is read only for a restore and by the bring-up
// tests.
//
// Why the card and not a build flag: the Kraken API secret and the WiFi
// password must never enter the repository, and baking them into the image
// means every rebuild and every shared binary carries them. A file on the
// card can be changed without reflashing, and it can be removed by pulling
// the card out.
//
// Two rules this module exists to enforce:
//
//  1. **A secret is never printed.** report() shows `set` or `missing` and
//     nothing else — not a prefix, not a length, not a truncated form.
//  2. **A value that does not fit is an error, never a truncation.** A
//     silently shortened secret would produce a valid-looking signature that
//     Kraken rejects, and that failure would be debugged against the wrong
//     system for hours.
//
// A missing file is told apart from a refused one (fileMissing()), because
// the person at the device needs a different sentence for each. Until
// 2026-12-28 this header called a missing file "a normal state, not a
// failure", on the grounds that the public market feed needs no credentials.
// That holds for the API key and not for the file: the WiFi credentials are
// in it too, so without it there is no network and no feed. The product
// treats a missing file like a refused one and stops with the reason on the
// glass (tests/m28_alarms/main.cpp).

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

namespace config_store {

// Kraken keys are base64: the API key is 56 characters and the private key
// 88. Sized with room to spare, and over-long values are rejected outright.
constexpr size_t MAX_SSID = 33;      // 32 + NUL, per 802.11
constexpr size_t MAX_PASS = 64;      // 63 + NUL, per WPA2
constexpr size_t MAX_API_KEY = 96;
constexpr size_t MAX_API_SECRET = 128;
constexpr size_t MAX_PAIR = 24;      // "XBT/EUR" and friends
constexpr size_t MAX_WATCH = 8;
constexpr size_t MAX_ALARMS = 8;

struct Alarm {
  char pair[MAX_PAIR];
  float level;
  bool above;  // true = fire when price rises through level
  uint8_t output;  // 0 or 1 — which isolated output to drive; NO_OUTPUT = none
};
constexpr uint8_t NO_OUTPUT = 2;  // shown on the display only

struct Values {
  char wifi_ssid[MAX_SSID];
  char wifi_pass[MAX_PASS];
  char api_key[MAX_API_KEY];
  char api_secret[MAX_API_SECRET];
  char fiat[8];  // valuation currency, e.g. "EUR"
  uint16_t chart_interval;  // candle minutes for the chart: 1,5,15,30,60,240,1440
  char timezone[48];        // display zone: a known name or a POSIX rule
  int8_t night_from;        // local hour the display goes dark, -1 = never
  int8_t night_to;          // local hour it comes back

  char watch[MAX_WATCH][MAX_PAIR];
  uint8_t watch_count;

  Alarm alarms[MAX_ALARMS];
  uint8_t alarm_count;
  uint8_t alarm_wake;  // 1 = a fired alarm lights the display in night mode
};

// Reads and parses the file. Returns false if it could not be read or if a
// line was malformed; lastError() says which line and why.
//
// lastError() is fit for the glass and the log: it never quotes the text of
// a line, with one exception - a wrong word of an `alarm = ...` line, 15
// characters at most. In particular it quotes neither a value nor
// an unknown key, since a line with its '=' missing or misplaced has the
// value where the key should be.
//
// After a false return values() holds the built-in defaults and nothing
// from the file: no SSID, no credentials, no watchlist, no alarms.
//
// The SD card must already be mounted.
bool load(const char *path = "/sd/kraken.conf");

// Appends alarms from a device-managed file (only `alarm = ...` lines, same
// syntax). Missing file is fine. Never touches the credentials.
bool loadAlarmsFile(const char *path = "/sd/alarms.conf");

// True when the last load() found no file. Distinct from a refused file so
// the caller can say which it was.
bool fileMissing();

const Values &values();

// The same parser, into a buffer of the caller's: values() stays as it is.
// `missing` (may be null) tells "no such file" from a refused one. After a
// false return `out` holds the built-in defaults.
bool parse(const char *path, Values *out, bool *missing);
bool parseAlarms(const char *path, Values *inout);

// Writes `v` in the syntax parse() reads. WiFi password and Kraken key only
// with `secrets`; without them the WiFi name is left out too, because a
// name without its password would replace a working pair on restore.
bool write(FILE *f, const Values &v, bool secrets);

// Whether both say the same, field by field (not the bytes behind a NUL).
bool same(const Values &a, const Values &b);

// The built-in defaults: what a file that says nothing means.
Values defaults();

// Takes over everything but WiFi and Kraken key. Safe while the net task
// runs, which holds pointers to the key.
void update(const Values &v);

// Makes `v` the configuration in use: the record from flash, or a file that
// was confirmed. Only before the net task runs - it reads the key from here.
void use(const Values &v);

// Replaces the alarms alone, which nothing outside the UI task reads.
void setAlarms(const Alarm *a, uint8_t n);

bool haveWifi();
bool haveApiCredentials();

// Prints what was found. Secrets appear only as `set` / `missing`.
void report();

// Overwrites the secret fields before dropping them. Call when credentials
// are rejected, so a bad secret does not linger in RAM for the rest of the
// run.
void clearSecrets();

const char *lastError();

}  // namespace config_store
