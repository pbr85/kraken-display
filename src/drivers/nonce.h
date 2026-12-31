// Kraken's request nonce: a strictly increasing 64-bit integer per API key.
//
// The conventional source is the clock in milliseconds, and on this board
// that is a trap. m15 measured that the RTC keeps no time across a power cut
// (no backup fitted), so after a cold boot the clock starts at 2000 — and a
// nonce below the last one Kraken saw fails EVERY private request with
// EAPI:Invalid nonce, and the docs say invalid nonces are rate-limited on top.
// Nothing on the device is broken, it just never authenticates again until
// the clock catches up, which could be years.
//
// So the nonce comes from a high-water mark in NVS, not from the clock:
//
//   nonce = max(stored + 1, epoch_ms when SNTP has synced)
//
// with the new ceiling written to flash BEFORE the value is handed out, so a
// crash between issue and use can never lead to reuse. A block of RESERVE
// values is claimed per write, so flash sees one write per thousand nonces
// rather than one per request. Each boot therefore skips ahead by up to
// RESERVE, which is harmless: Kraken wants increasing, not consecutive.
//
// Only an SNTP-synced clock may push the nonce forward. The RTC may not,
// because if it were ever set wrong-and-ahead (say 2090) the nonce would
// jump there permanently — still monotonic, still accepted by Kraken, but
// the key would then be unusable from any other client using millisecond
// nonces. SNTP cannot be wrong by decades; a battery-backed RTC can.

#pragma once

#include <stdint.h>

namespace nonce {

// Opens NVS and claims the first block. Must run before next().
bool begin();

// The next nonce. Returns 0 on failure (NVS write refused), and 0 is never a
// valid nonce from this module, so callers can test for it. Never returns a
// value that any earlier call — in this boot or any previous one — returned.
uint64_t next();

// The ceiling currently written to flash. Purely diagnostic.
uint64_t reservedCeiling();

// NVS commits so far. A flash write disables the cache for its duration, and
// interrupt handlers that live in flash cannot run meanwhile.
uint32_t flashWrites();

// The mark alone, for settings_store::eraseEverything(). Not while begin()
// has the store open. readMark() is false if there is none.
bool readMark(uint64_t *mark);
bool writeMark(uint64_t mark);

const char *lastError();

}  // namespace nonce
