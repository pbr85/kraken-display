// The account feed: Kraken WebSocket v2 private, balances channel.
//
// Where the token is fetched is the one design decision here, and it is a
// memory decision. m26 measured that the token's REST call is the peak —
// a third TLS session while both sockets are up — and the thing that
// fragments the heap. So the token is fetched BEFORE the socket exists:
// once before the first connect, and again in the DISCONNECTED handler,
// when the private socket's memory has just been released. The reconnect
// then subscribes with a token that is already in hand. Peak: two TLS
// sessions, never three. This is the lever the sanity check identified,
// and it costs nothing.
//
// Balances are held here and shown on the glass by ui. They are never
// printed to serial by this module; a serial log ends up in places a
// portfolio should not.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace account {

constexpr size_t MAX_ASSETS = 16;

struct Balance {
  char asset[12];  // Kraken v2 names: "BTC", "EUR", ...
  double balance;
};

// key/secret pointers must stay valid for the run — they are needed again
// at every reconnect. config_store's storage qualifies.
void begin(const char *api_key, const char *secret_b64);
void loop();

bool connected();
bool haveSnapshot();
uint32_t heartbeatAgeMs();
uint32_t tokensFetched();
uint32_t reconnects();
uint32_t updatesSeen();
const char *lastError();  // empty when nothing is wrong

// Test hook (m29): drop the socket on its own task at the next loop(), so
// reconnect and token refresh can be exercised on demand.
void requestDrop();

size_t count();
// Assets beyond MAX_ASSETS: those the last snapshot carried, plus those an
// update has named since, each counted once. They are not held and cannot
// be valued; whoever shows a total must say so.
size_t dropped();
// Counts up whenever the set of held assets may have changed: at every
// snapshot (the first, and one after each reconnect), and when an update
// brings an asset the table did not have. Whoever subscribes the valuation
// pairs compares it with the value it last acted on, so a pair the market
// table refuses is asked for again only when the set changes, not every
// pass. Read it under net_task::Lock together with the table.
uint32_t assetsVersion();
const Balance *at(size_t i);

}  // namespace account
