// The public market feed: Kraken WebSocket v2, ticker channel, no credentials.
//
// Holds one Tick per subscribed symbol and nothing else. Symbols come from
// two places — the card's watchlist, and whatever the account holds that
// needs valuing (ui asks for "<ASSET>/<fiat>" for each balance). Either may
// add a symbol after the socket is up; the subscribe goes out immediately.
//
// Liveness is heartbeatAgeMs(): Kraken sends one a second while subscribed
// (m25 counted 62 in 70 s). A stale heartbeat with connected() still true is
// the failure mode a socket cannot report about itself, and it is what m29
// will watch.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace market {

constexpr size_t MAX_SYMBOLS = 16;
constexpr size_t SYMBOL_LEN = 16;

struct Tick {
  char symbol[SYMBOL_LEN];
  double last, bid, ask, change_pct;
  uint32_t updated_ms;  // millis() of the last update; 0 = never
};

// Adds a symbol (e.g. "BTC/EUR"). Idempotent. Returns false when the table
// is full. Subscribes at once if the socket is up.
bool addSymbol(const char *symbol);

// Makes the table exactly these symbols, in this order: what stays keeps its
// price, what is new is subscribed, what is gone is unsubscribed. Returns how
// many did not fit. From the UI task; the net task does the sending.
size_t setSymbols(const char (*symbols)[SYMBOL_LEN], size_t n);

// Chart feed: subscribe to ohlc for one symbol (snapshot=false; history
// comes from REST, see app/history.h) and forward each candle to history.
void setChartSymbol(const char *symbol, uint16_t interval_min);

void begin();
void loop();

bool connected();
uint32_t heartbeatAgeMs();  // UINT32_MAX until the first heartbeat
uint32_t reconnects();

size_t count();
const Tick *at(size_t i);
const Tick *find(const char *symbol);  // nullptr if unknown or never updated

// Test hook (m29): drop the socket on its own task at the next loop().
void requestDrop();

}  // namespace market
