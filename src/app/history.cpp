#include "history.h"

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net_task.h"

extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace history {
namespace {

uint32_t *g_time = nullptr;  // PSRAM, the published set
float *g_close = nullptr;    // PSRAM
size_t g_n = 0;
uint32_t *g_time_tmp = nullptr;  // PSRAM, filled by a fetch, swapped in whole
float *g_close_tmp = nullptr;
size_t g_n_tmp = 0;
volatile bool g_loading = false;
char g_symbol[16] = "";
uint16_t g_interval = 0;
uint32_t g_gen = 0;
const char *g_err = "";

bool allocate() {
  if (g_time == nullptr) {
    g_time = static_cast<uint32_t *>(heap_caps_malloc(MAX_CANDLES * sizeof(uint32_t), MALLOC_CAP_SPIRAM));
    g_close = static_cast<float *>(heap_caps_malloc(MAX_CANDLES * sizeof(float), MALLOC_CAP_SPIRAM));
    g_time_tmp = static_cast<uint32_t *>(heap_caps_malloc(MAX_CANDLES * sizeof(uint32_t), MALLOC_CAP_SPIRAM));
    g_close_tmp = static_cast<float *>(heap_caps_malloc(MAX_CANDLES * sizeof(float), MALLOC_CAP_SPIRAM));
  }
  return g_time != nullptr && g_close != nullptr && g_time_tmp != nullptr && g_close_tmp != nullptr;
}

// Streaming parser for {"error":[],"result":{"<pair>":[[t,"o","h","l","c",...],...],"last":N}}.
// Tracks bracket depth; depth 2 is inside a candle; field 0 is the time,
// field 4 the close. Strings never contain brackets or commas here.
struct Parser {
  int depth = 0;
  bool in_str = false;
  int field = 0;
  char tok[24];
  size_t tok_n = 0;
  uint32_t t = 0;
  float c = 0.0f;
  bool done = false;

  void endToken() {
    tok[tok_n] = '\0';
    if (depth == 2 && tok_n > 0) {
      if (field == 0) {
        t = static_cast<uint32_t>(strtoul(tok, nullptr, 10));
      } else if (field == 4) {
        c = strtof(tok, nullptr);
      }
    }
    tok_n = 0;
  }
  void feed(char ch) {
    if (done) {
      return;
    }
    if (in_str) {
      if (ch == '"') {
        in_str = false;
      } else if (tok_n + 1 < sizeof(tok)) {
        tok[tok_n++] = ch;
      }
      return;
    }
    switch (ch) {
      case '"': in_str = true; break;
      case '[':
        endToken();
        ++depth;
        if (depth == 2) { field = 0; t = 0; c = 0.0f; }
        break;
      case ']':
        endToken();
        if (depth == 2) {
          // candle complete
          if (g_n_tmp < MAX_CANDLES) {
            g_time_tmp[g_n_tmp] = t;
            g_close_tmp[g_n_tmp] = c;
            ++g_n_tmp;
          }
        }
        --depth;
        if (depth == 0 && g_n_tmp > 0) {
          done = true;  // the candle array closed; "last" is not needed
        }
        break;
      case ',':
        endToken();
        if (depth == 2) { ++field; }
        break;
      default:
        if (depth == 2 && tok_n + 1 < sizeof(tok) && ch != ' ') {
          tok[tok_n++] = ch;
        }
        break;
    }
  }
};

}  // namespace

const char *restPair(const char *symbol, char *out, size_t cap) {
  // "BTC/EUR" -> "XBTEUR": Kraken's v0 API still calls bitcoin XBT.
  char base[13] = "", quote[8] = "";  // the longest base today is CHILLHOUSE
  sscanf(symbol, "%12[^/]/%7s", base, quote);
  if (strcmp(base, "BTC") == 0) {
    strcpy(base, "XBT");
  }
  snprintf(out, cap, "%s%s", base, quote);
  return out;
}

bool fetch(const char *symbol, uint16_t interval_min) {
  if (!allocate()) {
    g_err = "no PSRAM for candles";
    return false;
  }
  char pair[16];
  restPair(symbol, pair, sizeof(pair));
  char path[96];
  snprintf(path, sizeof(path), "/0/public/OHLC?pair=%s&interval=%u", pair,
           static_cast<unsigned>(interval_min));

  WiFiClientSecure tls;
  tls.setCACertBundle(x509_bundle_start, static_cast<size_t>(x509_bundle_end - x509_bundle_start));
  tls.setHandshakeTimeout(20);
  if (tls.connect("api.kraken.com", 443) != 1) {
    g_err = "TLS connect failed";
    g_loading = false;
    return false;
  }
  tls.printf("GET %s HTTP/1.1\r\nHost: api.kraken.com\r\nUser-Agent: waveshare-touch43b\r\n"
             "Accept: application/json\r\nConnection: close\r\n\r\n", path);

  // Skip headers, then stream the body through the parser — into the
  // temporary arrays, so the chart keeps showing the old data until the
  // new set is complete and swapped in under the lock.
  g_loading = true;
  g_n_tmp = 0;
  Parser p;
  bool in_headers = true;
  size_t line_n = 0;
  int status = 0;
  char line[96];
  const uint32_t deadline = millis() + 20000;
  while (millis() < deadline && !p.done) {
    if (tls.available() <= 0) {
      if (!tls.connected()) { break; }
      delay(5);
      continue;
    }
    const int ci = tls.read();
    if (ci < 0) { continue; }
    const char ch = static_cast<char>(ci);
    if (in_headers) {
      if (ch == '\n') {
        line[line_n] = '\0';
        if (status == 0) {
          const char *sp = strchr(line, ' ');
          status = sp ? atoi(sp + 1) : 0;
        } else if (line_n == 0 || (line_n == 1 && line[0] == '\r')) {
          in_headers = false;
        }
        line_n = 0;
      } else if (line_n + 1 < sizeof(line)) {
        line[line_n++] = ch;
      }
    } else {
      p.feed(ch);
    }
  }
  tls.stop();
  g_loading = false;
  if (status != 200) {
    g_err = "HTTP status not 200";
    return false;
  }
  if (g_n_tmp == 0) {
    g_err = "no candles in the reply";
    return false;
  }
  {
    net_task::Lock lock;
    uint32_t *ti = g_time; g_time = g_time_tmp; g_time_tmp = ti;
    float *cl = g_close; g_close = g_close_tmp; g_close_tmp = cl;
    g_n = g_n_tmp;
    strncpy(g_symbol, symbol, sizeof(g_symbol) - 1);
    g_interval = interval_min;
    ++g_gen;
  }
  g_err = "";
  return true;
}

bool loading() { return g_loading; }

void onCandle(uint32_t begin, float close) {
  if (g_n == 0) {
    return;
  }
  if (begin == g_time[g_n - 1]) {
    g_close[g_n - 1] = close;
  } else if (begin > g_time[g_n - 1]) {
    if (g_n == MAX_CANDLES) {
      memmove(g_time, g_time + 1, (MAX_CANDLES - 1) * sizeof(uint32_t));
      memmove(g_close, g_close + 1, (MAX_CANDLES - 1) * sizeof(float));
      --g_n;
    }
    g_time[g_n] = begin;
    g_close[g_n] = close;
    ++g_n;
  } else {
    return;  // older than what we have; ignore
  }
  ++g_gen;
}

size_t count() { return g_n; }
uint32_t timeAt(size_t i) { return i < g_n ? g_time[i] : 0; }
float closeAt(size_t i) { return i < g_n ? g_close[i] : 0.0f; }
const char *symbol() { return g_symbol; }
uint16_t intervalMin() { return g_interval; }
uint32_t generation() { return g_gen; }
const char *lastError() { return g_err; }

}  // namespace history
