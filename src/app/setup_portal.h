// The setup WiFi: an access point of the device's own, a DNS server that
// answers every name with the device, and the page a phone fills in.
//
// Why an own WiFi and not a page on the home network: the page takes the
// WiFi password and the Kraken key. Over plain HTTP on the home network
// everyone there could read them; here they cross only a WPA2 link whose
// password is made for this one session and shown on the glass. Being at
// the glass is the permission, so there is no login (SPEC, "Setup without
// the card").
//
// Everything that touches WiFi or a socket runs in one task on core 0. The
// UI polls status() and never blocks on the radio.
//
// The portal itself stores nothing. It tries the WiFi and then hands what was
// entered to a Check (app/setup_check), which tests the rest and stores it;
// without one (m30) the entry is wiped after the WiFi test.

#pragma once

#include <stdint.h>

#include "drivers/config_store.h"

namespace setup_portal {

enum class State : uint8_t {
  Off,         // not running; lastError() says why if it did not come up
  Starting,    // scanning, then bringing the access point up
  Waiting,     // up, no phone
  Joined,      // a phone is on the setup WiFi
  Testing,     // trying the WiFi that was entered
  WifiFailed,  // that did not work; the page is still there
  KeyFailed,   // online and stored, but Kraken rejects the key; page still there
  Done,        // finished; the setup WiFi is off again
  TimedOut,    // nobody finished in time; off again
};

enum class Step : uint8_t { Wifi, Clock, Prices, Account, Count };
enum class StepState : uint8_t { Pending, Running, Ok, Failed, Skipped };
struct StepStatus {
  StepState state;
  char detail[64];
};

struct Entry {
  char ssid[config_store::MAX_SSID];
  char pass[config_store::MAX_PASS];
  char key[config_store::MAX_API_KEY];  // empty: none entered
  char secret[config_store::MAX_API_SECRET];
};

enum class Verdict : uint8_t { Ok, KeyRejected, NotStored };
using Report = void (*)(Step, StepState, const char *detail);

// Called in the portal's task once the WiFi that was entered works. `base`
// is what the device has; the check updates it to what it stored. pump()
// serves the page and must be called while waiting.
using Check = Verdict (*)(const Entry &e, config_store::Values *base, Report report, void (*pump)());

struct Status {
  State state;
  uint32_t version;  // changes with everything but the countdown and counters
  StepStatus steps[static_cast<int>(Step::Count)];
  bool not_stored;   // Done, but the settings could not be written
  char ssid[33];      // the setup WiFi
  char password[16];  // for the glass only, never for serial
  uint32_t remaining_ms;
  uint8_t phones;
  char tested_ssid[33];  // what the phone entered
  char tested_ip[16];
  bool key_entered;
  // What the phone did, for judging the captive page on real phones.
  uint16_t networks;   // found by the scan
  uint32_t pages;      // setup page served
  uint32_t redirects;  // any other address, sent to the page
  uint32_t rejected;   // forms refused
};

constexpr uint32_t OPEN_MS = 10 * 60 * 1000;
constexpr const char *URL = "http://192.168.4.1/";

// Starts the task and returns at once. False if it is still running.
// The station must not be in use: the feeds are stopped by the caller.
// `base` is copied; the page offers to keep its WiFi password and key.
bool begin(const config_store::Values *base = nullptr, Check check = nullptr);

// Asks the task to close everything. running() turns false when it has.
void end();
bool running();

Status status();
const char *lastError();  // static string, never null

}  // namespace setup_portal
