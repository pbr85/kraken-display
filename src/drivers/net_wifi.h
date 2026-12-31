// Station-mode WiFi bring-up.
//
// Deliberately thin: association and status, nothing else. It exists so the
// milestone tests do not each hand-roll a connect loop, and so the one thing
// that matters for Phase 2 — what the radio costs in internal RAM — is
// attributable to a single call.
//
// The scarce resource here is internal RAM, not PSRAM. The WiFi stack and
// mbedTLS both allocate from it and neither can be pushed into PSRAM under
// this toolchain (see SPEC, "Toolchain findings"). That is the opposite of
// Phase 1, where PSRAM bandwidth was the constraint and internal RAM was
// plentiful.

#pragma once

#include <stdint.h>

namespace net_wifi {

struct Config {
  const char *ssid;
  const char *password;
  uint32_t connect_timeout_ms;

  Config() : ssid(nullptr), password(nullptr), connect_timeout_ms(20000) {}
};

// Associates and waits for DHCP. Returns false on timeout or missing
// credentials; lastError() then says which.
bool begin(const Config &cfg);

// The first half of begin(): starts the association and returns at once,
// for a caller that cannot block. True means "started", not "connected" -
// poll connected(). Safe to call again: the core registers its handlers and
// creates its netif once, and a second call only sets the station config
// and asks for a connect. Two things to know before calling it repeatedly
// (both read from the core's STA.cpp, neither measured here): the core
// retries by itself after most disconnect reasons, "AP not found" included,
// so this is the fallback for the reasons it gives up on; and called while
// the station is associated it disconnects first (up to 1 s, blocking) -
// check associated() before.
bool start(const Config &cfg);

// Called instead of delay(50) inside begin()'s wait, so a caller can keep a
// screen animating while the radio associates. nullptr restores the delay.
void setWaitHook(void (*fn)());

bool connected();

// Associated with the access point, with or without a lease yet. Between
// association and the lease, connected() is still false and the DHCP client
// is retrying on its own; a start() then would throw the association away.
bool associated();

// Dotted quad, "0.0.0.0" until a lease arrives. Never returns null.
const char *ipAddress();

// Negative dBm. 0 when not associated.
int rssiDbm();

// Static string, never null. Empty when nothing has failed.
const char *lastError();

// Disconnects and powers the radio down, so its internal-RAM cost can be
// measured by difference.
void end();

}  // namespace net_wifi
