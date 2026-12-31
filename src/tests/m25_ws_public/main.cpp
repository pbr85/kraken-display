// m25 — Kraken's public WebSocket v2, no credentials.
//
// Two questions, in order:
//
//  1. The library question SPEC left open. esp_websocket_client is not in
//     the prebuilt core, so this is either a userspace library over
//     WiFiClientSecure or an in-house RFC 6455 client. The candidate library
//     (links2004/WebSockets) was checked, not assumed: it has
//     beginSslWithBundle(), so the IDF certificate bundle from m21 works
//     unchanged, and it has const char* overloads beside its String ones.
//     So it is tried first, and it is measured — internal RAM at every
//     stage, and what a minute of live market data does to it. An in-house
//     client is only justified if these numbers say so.
//
//  2. That Kraken v2 actually delivers: subscribe to ticker for every pair
//     on the card's watchlist and to 1-minute ohlc for the first, parse the
//     JSON with cJSON (IDF's own, no Arduino String), and print what
//     arrives. Heartbeats are counted, because Kraken sends one a second
//     while subscribed and their absence is the liveness signal m29 will
//     need.
//
// ohlc is subscribed with snapshot=false. The snapshot is up to 720 candles
// in one frame, far past the buffers this build allows; how m27's chart
// gets its history — REST OHLC streamed and parsed incrementally, or a
// PSRAM-sized frame buffer — is m27's decision, and it is noted in SPEC.

#include <Arduino.h>
#include <WebSocketsClient.h>
#include <cJSON.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <string.h>

#include "drivers/config_store.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/net_wifi.h"
#include "drivers/sdcard.h"

extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace {

bool g_ok = true;
WebSocketsClient g_ws;
bool g_connected = false;
bool g_subscribed = false;
uint32_t g_connect_count = 0;

struct Counts {
  uint32_t ticker, ohlc, heartbeat, status, method, other, parse_fail, text;
  size_t largest_frame;
} g_n = {};

struct Tick {
  char symbol[16];
  double last, bid, ask, change_pct;
  uint32_t updates;
};
Tick g_ticks[config_store::MAX_WATCH] = {};
uint8_t g_tick_count = 0;

uint32_t internalFree() {
  return static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
uint32_t internalLargest() {
  return static_cast<uint32_t>(
      heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

void heapLine(const char *stage) {
  Serial.printf("  heap %-22s internal %7u free, largest %7u, low-water %7u\n",
                stage, static_cast<unsigned>(internalFree()),
                static_cast<unsigned>(internalLargest()),
                static_cast<unsigned>(
                    heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
}

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

Tick *tickFor(const char *symbol) {
  for (uint8_t i = 0; i < g_tick_count; ++i) {
    if (strcmp(g_ticks[i].symbol, symbol) == 0) {
      return &g_ticks[i];
    }
  }
  if (g_tick_count < config_store::MAX_WATCH) {
    Tick *t = &g_ticks[g_tick_count++];
    strncpy(t->symbol, symbol, sizeof(t->symbol) - 1);
    return t;
  }
  return nullptr;
}

double num(const cJSON *obj, const char *key) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsNumber(v) ? v->valuedouble : 0.0;
}

const char *str(const cJSON *obj, const char *key) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
  return cJSON_IsString(v) ? v->valuestring : "";
}

void subscribe() {
  // One subscribe per channel. Symbols come from the card's watchlist.
  char msg[320];
  size_t n = snprintf(msg, sizeof(msg),
                      "{\"method\":\"subscribe\",\"params\":{\"channel\":"
                      "\"ticker\",\"symbol\":[");
  const config_store::Values &v = config_store::values();
  for (uint8_t i = 0; i < v.watch_count && n < sizeof(msg) - 24; ++i) {
    n += snprintf(msg + n, sizeof(msg) - n, "%s\"%s\"", i ? "," : "",
                  v.watch[i]);
  }
  snprintf(msg + n, sizeof(msg) - n, "]}}");
  g_ws.sendTXT(msg);
  Serial.printf("  -> %s\n", msg);

  if (v.watch_count > 0) {
    snprintf(msg, sizeof(msg),
             "{\"method\":\"subscribe\",\"params\":{\"channel\":\"ohlc\","
             "\"symbol\":[\"%s\"],\"interval\":1,\"snapshot\":false}}",
             v.watch[0]);
    g_ws.sendTXT(msg);
    Serial.printf("  -> %s\n", msg);
  }
  g_subscribed = true;
}

void handleText(const uint8_t *payload, size_t len) {
  ++g_n.text;
  if (len > g_n.largest_frame) {
    g_n.largest_frame = len;
  }
  cJSON *root = cJSON_ParseWithLength(reinterpret_cast<const char *>(payload),
                                      len);
  if (root == nullptr) {
    ++g_n.parse_fail;
    Serial.printf("  parse fail (%u bytes): %.80s\n", static_cast<unsigned>(len),
                  payload);
    return;
  }
  const char *channel = str(root, "channel");
  const char *method = str(root, "method");
  if (method[0] != '\0') {
    ++g_n.method;
    const cJSON *success = cJSON_GetObjectItemCaseSensitive(root, "success");
    Serial.printf("  <- %s: %s%s%s\n", method,
                  cJSON_IsTrue(success) ? "ok" : "REJECTED", *str(root, "error") ? " — " : "",
                  str(root, "error"));
    if (!cJSON_IsTrue(success)) {
      fail("Kraken rejected a request — see above");
    }
  } else if (strcmp(channel, "heartbeat") == 0) {
    ++g_n.heartbeat;
  } else if (strcmp(channel, "status") == 0) {
    ++g_n.status;
    const cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "data"), 0);
    Serial.printf("  <- status: system %s, api %s\n", str(d, "system"),
                  str(d, "api_version"));
  } else if (strcmp(channel, "ticker") == 0) {
    ++g_n.ticker;
    const cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "data"), 0);
    Tick *t = tickFor(str(d, "symbol"));
    if (t != nullptr) {
      t->last = num(d, "last");
      t->bid = num(d, "bid");
      t->ask = num(d, "ask");
      t->change_pct = num(d, "change_pct");
      ++t->updates;
    }
  } else if (strcmp(channel, "ohlc") == 0) {
    ++g_n.ohlc;
    const cJSON *d = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "data"), 0);
    Serial.printf("  <- ohlc %s o %.2f h %.2f l %.2f c %.2f  %s\n", str(d, "symbol"),
                  num(d, "open"), num(d, "high"), num(d, "low"),
                  num(d, "close"), str(d, "interval_begin"));
  } else {
    ++g_n.other;
    Serial.printf("  <- other (%u bytes): %.100s\n", static_cast<unsigned>(len),
                  payload);
  }
  cJSON_Delete(root);
}

void onEvent(WStype_t type, uint8_t *payload, size_t len) {
  switch (type) {
    case WStype_CONNECTED:
      ++g_connect_count;
      g_connected = true;
      Serial.printf("  ws connected (#%u), path %s\n",
                    static_cast<unsigned>(g_connect_count), payload);
      heapLine("ws connected");
      subscribe();
      break;
    case WStype_DISCONNECTED:
      g_connected = false;
      g_subscribed = false;
      Serial.println("  ws DISCONNECTED");
      break;
    case WStype_TEXT:
      handleText(payload, len);
      break;
    case WStype_ERROR:
      Serial.printf("  ws error: %.*s\n", static_cast<int>(len), payload);
      break;
    case WStype_PING:
    case WStype_PONG:
      break;
    default:
      break;
  }
}

bool bringUpWifi() {
  const bool card = sdcard::begin();
  const bool loaded = card && config_store::load();
  sdcard::end();
  if (!loaded) {
    fail(card ? config_store::lastError() : sdcard::lastError());
    return false;
  }
  if (!config_store::haveWifi()) {
    fail("no wifi_ssid in /kraken.conf");
    return false;
  }
  net_wifi::Config w;
  w.ssid = config_store::values().wifi_ssid;
  w.password = config_store::values().wifi_pass;
  if (!net_wifi::begin(w)) {
    fail(net_wifi::lastError());
    return false;
  }
  Serial.printf("  wifi           %s, %d dBm\n", net_wifi::ipAddress(),
                net_wifi::rssiDbm());
  return true;
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m25 public WebSocket v2 ===");
  heapLine("boot");
  if (!i2c_bus::begin() || !ch422g::begin()) {
    fail("bus/expander bring-up failed");
    return;
  }
  if (!bringUpWifi()) {
    return;
  }
  if (config_store::values().watch_count == 0) {
    fail("no watch pairs on the card — nothing to subscribe to");
    return;
  }
  heapLine("wifi up");

  g_ws.onEvent(onEvent);
  g_ws.setReconnectInterval(5000);
  g_ws.beginSslWithBundle("ws.kraken.com", 443, "/v2", x509_bundle_start,
                          static_cast<size_t>(x509_bundle_end - x509_bundle_start),
                          nullptr);
  heapLine("ws begin");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  // Never block on the USB-CDC. The default 100 ms TX timeout applies to
  // every write while a host is "connected" (DTR held) but not reading — a
  // serial monitor opened and closed without dropping DTR leaves exactly
  // that state — and the 10 s report then stalled the loop for ~9 s of
  // every 10: the clock "ticked every ten seconds". Found 2026-09-06 after
  // a day of chasing it in the display path; SPEC, m27/m28.
  Serial.setTxTimeoutMs(0);
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  delay(200);
  esp_log_level_set("*", ESP_LOG_NONE);
  run();
}

void loop() {
  static uint32_t last = 0;
  g_ws.loop();
  if (millis() - last >= 10000) {
    last = millis();
    Serial.println();
    Serial.printf("  [%3lus] ws %s  text %u  ticker %u  ohlc %u  heartbeat %u  "
                  "method %u  status %u  other %u  parse-fail %u  largest %u B\n",
                  static_cast<unsigned long>(millis() / 1000),
                  g_connected ? "up" : "DOWN", g_n.text, g_n.ticker, g_n.ohlc,
                  g_n.heartbeat, g_n.method, g_n.status, g_n.other,
                  g_n.parse_fail, static_cast<unsigned>(g_n.largest_frame));
    for (uint8_t i = 0; i < g_tick_count; ++i) {
      const Tick &t = g_ticks[i];
      Serial.printf("      %-8s last %11.2f  bid %11.2f  ask %11.2f  24h %+6.2f%%  (%u updates)\n",
                    t.symbol, t.last, t.bid, t.ask, t.change_pct, t.updates);
    }
    heapLine("steady");
    Serial.printf("  [state] %s\n", g_ok ? "ok" : "FAIL");
  }
  delay(2);
}
