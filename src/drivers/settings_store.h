// The device's settings in internal flash (NVS): the one source of truth
// since m31. Until then /kraken.conf on the card was read at every boot.
//
// One record, written whole: WiFi, Kraken key, watchlist, alarms and the
// display settings (config_store::Values), behind a header with a version
// and a checksum. A record that is damaged is reported as damaged. It never
// turns into defaults without a word: the sibling project lost a
// configuration exactly that way.
//
// The secrets lie in flash in plain text, readable by whoever holds the
// device, as they were on the card. The protection is the read-only key
// (SPEC, "The security posture is the read-only key").

#pragma once

#include <stdint.h>

#include "config_store.h"

namespace settings_store {

enum class Load : uint8_t {
  Ok,
  Empty,    // never configured, or erased
  Damaged,  // there is a record, and it cannot be used
  Failed,   // the flash or NVS did not answer
};

// Reads the record into `out`, which is left alone unless the result is Ok.
Load load(config_store::Values *out);

// Writes the record, reads it back and compares. NVS keeps the old record
// until the new one is complete, so a power cut leaves one of the two.
bool save(const config_store::Values &v);

// Erases the whole NVS partition, not just the record, and writes the nonce
// mark back: it is no secret, and without it the same key could be refused
// later (nonce.h). Only at boot, before WiFi and nonce::begin() use NVS.
bool eraseEverything();

// Whether this boot loaded or stored a record.
bool present();

const char *lastError();  // static string, never null, never a value

// For any buffer that held Values: a plain memset may be optimised away.
void wipe(void *p, uint32_t n);

}  // namespace settings_store
