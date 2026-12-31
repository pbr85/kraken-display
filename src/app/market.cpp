#include "market.h"

#include <Arduino.h>
#include <WebSocketsClient.h>
#include <cJSON.h>
#include <string.h>

#include "history.h"
#include "net_task.h"

extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace market {
namespace {

WebSocketsClient g_ws;
bool g_up = false;
uint32_t g_connects = 0;
uint32_t g_last_hb_ms = 0;
volatile bool g_drop = false;
char g_chart_sym[SYMBOL_LEN] = "";
uint16_t g_chart_interval = 0;

// "2026-09-06T11:27:00.000000000Z" -> epoch seconds. Days-from-civil, no
// libc time zone involved: Kraken's stamps are UTC by definition.
uint32_t isoToEpoch(const char *iso) {
  int y, mo, d, hh, mm, ss;
  if (sscanf(iso, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &hh, &mm, &ss) != 6) {
    return 0;
  }
  y -= mo <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  const long days = era * 146097L + static_cast<long>(doe) - 719468L;
  return static_cast<uint32_t>(days * 86400L + hh * 3600 + mm * 60 + ss);
}

void subscribeChart() {
  if (g_chart_sym[0] == '\0') {
    return;
  }
  char msg[200];
  snprintf(msg, sizeof(msg),
           "{\"method\":\"subscribe\",\"params\":{\"channel\":\"ohlc\",\"symbol\":[\"%s\"],"
           "\"interval\":%u,\"snapshot\":false}}",
           g_chart_sym, static_cast<unsigned>(g_chart_interval));
  g_ws.sendTXT(msg);
}
Tick g_ticks[MAX_SYMBOLS];
bool g_pending[MAX_SYMBOLS];  // added from the UI task, not yet subscribed
size_t g_count = 0;
char g_gone[MAX_SYMBOLS][SYMBOL_LEN];  // to unsubscribe
size_t g_gone_n = 0;

const char *str(const cJSON *o, const char *k) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
  return cJSON_IsString(v) ? v->valuestring : "";
}
double num(const cJSON *o, const char *k) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
  return cJSON_IsNumber(v) ? v->valuedouble : 0.0;
}

Tick *slot(const char *symbol) {
  for (size_t i = 0; i < g_count; ++i) {
    if (strcmp(g_ticks[i].symbol, symbol) == 0) {
      return &g_ticks[i];
    }
  }
  return nullptr;
}

void sendTicker(const char *method, const char *symbol) {
  char msg[160];
  snprintf(msg, sizeof(msg),
           "{\"method\":\"%s\",\"params\":{\"channel\":\"ticker\","
           "\"symbol\":[\"%s\"]}}",
           method, symbol);
  g_ws.sendTXT(msg);
}

void subscribeAll() {
  net_task::Lock lock;
  g_gone_n = 0;  // a new session starts with no subscriptions
  for (size_t i = 0; i < g_count; ++i) {
    sendTicker("subscribe", g_ticks[i].symbol);
    g_pending[i] = false;
  }
  subscribeChart();
}

// Subscribes whatever the UI task queued since the last pass. Runs on the
// net task, which is the only place a socket may be written.
void drainPending() {
  if (!g_up) {
    return;
  }
  net_task::Lock lock;
  // First: a pair taken out and put back at once is in both lists.
  for (size_t i = 0; i < g_gone_n; ++i) {
    sendTicker("unsubscribe", g_gone[i]);
  }
  g_gone_n = 0;
  for (size_t i = 0; i < g_count; ++i) {
    if (g_pending[i]) {
      sendTicker("subscribe", g_ticks[i].symbol);
      g_pending[i] = false;
    }
  }
}

void onText(const uint8_t *payload, size_t len) {
  cJSON *root = cJSON_ParseWithLength(reinterpret_cast<const char *>(payload), len);
  if (root == nullptr) {
    return;
  }
  const char *channel = str(root, "channel");
  if (strcmp(channel, "heartbeat") == 0) {
    g_last_hb_ms = millis();
  } else if (strcmp(channel, "ohlc") == 0) {
    const cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "data"), 0);
    if (d != nullptr && strcmp(str(d, "symbol"), g_chart_sym) == 0 &&
        static_cast<uint16_t>(num(d, "interval")) == g_chart_interval) {
      net_task::Lock lock;
      history::onCandle(isoToEpoch(str(d, "interval_begin")), static_cast<float>(num(d, "close")));
    }
  } else if (strcmp(channel, "ticker") == 0) {
    const cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "data"), 0);
    net_task::Lock lock;
    Tick *t = slot(str(d, "symbol"));
    if (t != nullptr) {
      t->last = num(d, "last");
      t->bid = num(d, "bid");
      t->ask = num(d, "ask");
      t->change_pct = num(d, "change_pct");
      t->updated_ms = millis();
    }
  }
  cJSON_Delete(root);
}

void onEvent(WStype_t type, uint8_t *payload, size_t len) {
  switch (type) {
    case WStype_CONNECTED:
      ++g_connects;
      g_up = true;
      subscribeAll();
      break;
    case WStype_DISCONNECTED:
      g_up = false;
      break;
    case WStype_TEXT:
      onText(payload, len);
      break;
    default:
      break;
  }
}

}  // namespace

bool addSymbol(const char *symbol) {
  net_task::Lock lock;
  if (slot(symbol) != nullptr) {
    return true;
  }
  if (g_count >= MAX_SYMBOLS || strlen(symbol) + 1 > SYMBOL_LEN) {
    return false;
  }
  Tick &t = g_ticks[g_count];
  memset(&t, 0, sizeof(t));
  strcpy(t.symbol, symbol);
  // Queued, not sent: this may be the UI task. The net task sends.
  g_pending[g_count] = true;
  ++g_count;
  return true;
}

size_t setSymbols(const char (*symbols)[SYMBOL_LEN], size_t n) {
  net_task::Lock lock;
  static Tick ticks[MAX_SYMBOLS];  // too much for the caller's stack
  bool pending[MAX_SYMBOLS];
  size_t count = 0, refused = 0;
  for (size_t i = 0; i < n; ++i) {
    bool twice = false;
    for (size_t k = 0; k < count; ++k) {
      twice = twice || strcmp(ticks[k].symbol, symbols[i]) == 0;
    }
    if (twice) {
      continue;
    }
    if (count >= MAX_SYMBOLS) {
      ++refused;
      continue;
    }
    const Tick *old = slot(symbols[i]);
    if (old != nullptr) {
      ticks[count] = *old;
      pending[count] = g_pending[old - g_ticks];
    } else {
      memset(&ticks[count], 0, sizeof(Tick));
      strlcpy(ticks[count].symbol, symbols[i], SYMBOL_LEN);
      pending[count] = true;
    }
    ++count;
  }
  for (size_t i = 0; i < g_count; ++i) {
    bool kept = false;
    for (size_t k = 0; k < count; ++k) {
      kept = kept || strcmp(ticks[k].symbol, g_ticks[i].symbol) == 0;
    }
    if (!kept && !g_pending[i] && g_gone_n < MAX_SYMBOLS) {
      memcpy(g_gone[g_gone_n++], g_ticks[i].symbol, SYMBOL_LEN);
    }
  }
  memcpy(g_ticks, ticks, sizeof(g_ticks));
  memcpy(g_pending, pending, sizeof(bool) * count);
  g_count = count;
  return refused;
}

void begin() {
  g_ws.onEvent(onEvent);
  g_ws.setReconnectInterval(5000);
  g_ws.beginSslWithBundle("ws.kraken.com", 443, "/v2", x509_bundle_start,
                          static_cast<size_t>(x509_bundle_end - x509_bundle_start),
                          nullptr);
}

void loop() {
  if (g_drop) {
    g_drop = false;
    g_ws.disconnect();
  }
  g_ws.loop();
  drainPending();
}
void requestDrop() { g_drop = true; }

void setChartSymbol(const char *symbol, uint16_t interval_min) {
  // Runs on the net task (net_task.cpp), the socket's owner: it may send.
  if (g_up && g_chart_sym[0] != '\0' && (strcmp(g_chart_sym, symbol) != 0 || g_chart_interval != interval_min)) {
    char msg[200];
    snprintf(msg, sizeof(msg),
             "{\"method\":\"unsubscribe\",\"params\":{\"channel\":\"ohlc\",\"symbol\":[\"%s\"],"
             "\"interval\":%u}}",
             g_chart_sym, static_cast<unsigned>(g_chart_interval));
    g_ws.sendTXT(msg);
  }
  strncpy(g_chart_sym, symbol, sizeof(g_chart_sym) - 1);
  g_chart_interval = interval_min;
  addSymbol(symbol);
  if (g_up) {
    subscribeChart();
  }
}

bool connected() { return g_up; }

uint32_t heartbeatAgeMs() {
  return g_last_hb_ms == 0 ? UINT32_MAX : millis() - g_last_hb_ms;
}

uint32_t reconnects() { return g_connects > 0 ? g_connects - 1 : 0; }

size_t count() { return g_count; }

const Tick *at(size_t i) { return i < g_count ? &g_ticks[i] : nullptr; }

const Tick *find(const char *symbol) {
  const Tick *t = slot(symbol);
  return (t != nullptr && t->updated_ms != 0) ? t : nullptr;
}

}  // namespace market
