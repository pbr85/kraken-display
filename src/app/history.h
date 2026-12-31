// Price history for the chart: Kraken's public REST OHLC, then live
// candles from the WebSocket ohlc channel.
//
// The snapshot problem from m25, decided: the WS ohlc snapshot is up to
// 720 candles in one frame, far past what the socket library buffers. So
// history is loaded once over HTTPS from /0/public/OHLC and PARSED AS IT
// STREAMS — a small state machine over the bytes keeps only the close and
// the time of each candle, never the JSON. 720 candles are 5.8 KB in
// PSRAM; the ~70 KB reply never exists in memory.
//
// The fetch is one TLS session and runs on the net task before the two
// sockets exist (net_task.cpp), so it never overlaps them — the same rule
// as the token call.
//
// Kraken naming: WebSocket v2 says "BTC/EUR", the v0 REST API wants
// "XBTEUR". restPair() does the mapping; the result key ("XXBTZEUR") is
// never needed because the parser takes the first array of candles it
// meets, whatever it is called.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace history {

constexpr size_t MAX_CANDLES = 720;

// Fetch <symbol>'s candles at interval_min (Kraken: 1,5,15,30,60,240,
// 1440,...). Blocking; several seconds. False on any failure, lastError()
// says which. Safe to call again; it replaces the data.
bool fetch(const char *symbol, uint16_t interval_min);

// Live update from the WS ohlc channel: a candle with this start time is
// updated in place, a newer one is appended (oldest dropped when full).
void onCandle(uint32_t interval_begin_epoch, float close);

size_t count();
uint32_t timeAt(size_t i);
float closeAt(size_t i);
const char *symbol();
uint16_t intervalMin();
uint32_t generation();  // bumps on every change, so a chart can redraw only when needed

// "BTC/EUR" -> "XBTEUR" (Kraken v0 altname), in out[]. Returns out.
const char *restPair(const char *symbol, char *out, size_t cap);

bool loading();  // a fetch is in progress on the net task

const char *lastError();

}  // namespace history
