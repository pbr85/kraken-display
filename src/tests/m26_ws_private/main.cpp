// m26 — Kraken's private WebSocket v2: the balances channel.
//
// Builds on everything before it, deliberately all at once, because that is
// the product's shape: WiFi (m21), credentials from the card (m22), SNTP so
// the nonce sits at the clock (m23), a signed REST call for the token
// (m24), and the public ticker socket kept up alongside (m25) so the
// private socket is the SECOND concurrent TLS session — the case m21
// measured the budget for.
//
// Three things are checked:
//
//  1. GetWebSocketsToken, then wss://ws-auth.kraken.com/v2 with the token
//     in params.token, then the balances snapshot. Assets are counted and
//     never printed — the reply is the user's portfolio.
//  2. Internal RAM with both sockets live, and a REST call made while both
//     are — the three-session peak.
//  3. Token refresh on reconnect. The token is good for 15 minutes for
//     connecting; a live session stays authenticated afterwards. So refresh
//     belongs at connect time, not on a timer. To exercise that path in
//     minutes rather than a quarter hour, this test treats a token as stale
//     after TOKEN_STALE_S and forces a disconnect at RECONNECT_AT_S: the
//     reconnect must fetch a fresh token and land a second snapshot. The
//     real 15-minute expiry is NOT waited for here; SPEC says so.

#include <Arduino.h>
#include <WebSocketsClient.h>
#include <cJSON.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <string.h>

#include "drivers/config_store.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/kraken_rest.h"
#include "drivers/net_wifi.h"
#include "drivers/nonce.h"
#include "drivers/rtc_pcf85063.h"
#include "drivers/sdcard.h"
#include "drivers/time_sync.h"

extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace {

constexpr uint32_t TOKEN_STALE_S = 45;     // test value; product: ~13 min
constexpr uint32_t RECONNECT_AT_S = 70;    // force a drop once, here

bool g_ok = true;
WebSocketsClient g_pub;
WebSocketsClient g_priv;
bool g_pub_up = false;
bool g_priv_up = false;

char g_token[128] = "";
uint32_t g_token_at_s = 0;      // millis()/1000 when fetched
uint32_t g_token_expires = 0;
uint32_t g_tokens_fetched = 0;
bool g_forced_drop = false;

struct Counts {
  uint32_t pub_text, pub_ticker, pub_heartbeat;
  uint32_t priv_text, priv_heartbeat, snapshots, updates, method, other, parse_fail;
  uint32_t priv_connects;
  int assets_in_snapshot;
} g_n = {};

uint32_t internalFree() {
  return static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}
void heapLine(const char *stage) {
  Serial.printf("  heap %-24s internal %7u free, largest %7u, low-water %7u\n",
                stage, static_cast<unsigned>(internalFree()),
                static_cast<unsigned>(
                    heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(
                    heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
}
void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}
const char *str(const cJSON *o, const char *k) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
  return cJSON_IsString(v) ? v->valuestring : "";
}

bool fetchToken(const char *why) {
  const config_store::Values &v = config_store::values();
  Serial.printf("  token: fetching (%s) ...\n", why);
  if (!kraken_rest::getWebSocketsToken(v.api_key, v.api_secret, g_token,
                                       sizeof(g_token), &g_token_expires)) {
    fail(kraken_rest::lastError());
    return false;
  }
  g_token_at_s = millis() / 1000;
  ++g_tokens_fetched;
  Serial.printf("  token: ok, %u chars, expires in %u s (value not shown)\n",
                static_cast<unsigned>(strlen(g_token)),
                static_cast<unsigned>(g_token_expires));
  return true;
}

void subscribePrivate() {
  const uint32_t age = millis() / 1000 - g_token_at_s;
  if (g_token[0] == '\0' || age > TOKEN_STALE_S) {
    if (!fetchToken(g_token[0] == '\0' ? "none yet" : "stale for this connect")) {
      return;
    }
  } else {
    Serial.printf("  token: reusing, %u s old\n", static_cast<unsigned>(age));
  }
  char msg[256];
  snprintf(msg, sizeof(msg),
           "{\"method\":\"subscribe\",\"params\":{\"channel\":\"balances\","
           "\"token\":\"%s\"}}",
           g_token);
  g_priv.sendTXT(msg);
  Serial.println("  -> subscribe balances (token elided)");
}

void subscribePublic() {
  char msg[320];
  size_t n = snprintf(msg, sizeof(msg),
                      "{\"method\":\"subscribe\",\"params\":{\"channel\":"
                      "\"ticker\",\"symbol\":[");
  const config_store::Values &v = config_store::values();
  for (uint8_t i = 0; i < v.watch_count && n < sizeof(msg) - 24; ++i) {
    n += snprintf(msg + n, sizeof(msg) - n, "%s\"%s\"", i ? "," : "", v.watch[i]);
  }
  snprintf(msg + n, sizeof(msg) - n, "]}}");
  g_pub.sendTXT(msg);
}

void onPrivText(const uint8_t *payload, size_t len) {
  ++g_n.priv_text;
  cJSON *root = cJSON_ParseWithLength(reinterpret_cast<const char *>(payload), len);
  if (root == nullptr) {
    ++g_n.parse_fail;
    return;
  }
  const char *channel = str(root, "channel");
  const char *method = str(root, "method");
  if (method[0] != '\0') {
    ++g_n.method;
    const bool ok = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "success"));
    Serial.printf("  <- priv %s: %s%s%s\n", method, ok ? "ok" : "REJECTED",
                  *str(root, "error") ? " — " : "", str(root, "error"));
    if (!ok) {
      fail("Kraken rejected the private subscribe — see above");
    }
  } else if (strcmp(channel, "heartbeat") == 0) {
    ++g_n.priv_heartbeat;
  } else if (strcmp(channel, "balances") == 0) {
    const char *type = str(root, "type");
    const int n = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(root, "data"));
    if (strcmp(type, "snapshot") == 0) {
      ++g_n.snapshots;
      g_n.assets_in_snapshot = n;
      Serial.printf("  <- balances snapshot #%u: %d assets (values not shown)\n",
                    g_n.snapshots, n);
    } else {
      ++g_n.updates;
      Serial.printf("  <- balances update: %d entries (values not shown)\n", n);
    }
  } else if (strcmp(channel, "status") == 0) {
    Serial.println("  <- priv status");
  } else {
    ++g_n.other;
    // Not echoed: an unknown private-channel message could carry account
    // data. Its channel name is enough to investigate.
    Serial.printf("  <- priv other channel '%s' (%u bytes, not shown)\n", channel,
                  static_cast<unsigned>(len));
  }
  cJSON_Delete(root);
}

void onPriv(WStype_t type, uint8_t *payload, size_t len) {
  switch (type) {
    case WStype_CONNECTED:
      ++g_n.priv_connects;
      g_priv_up = true;
      Serial.printf("  priv ws connected (#%u)\n", g_n.priv_connects);
      heapLine("both sockets up");
      subscribePrivate();
      break;
    case WStype_DISCONNECTED:
      g_priv_up = false;
      Serial.println("  priv ws DISCONNECTED");
      break;
    case WStype_TEXT:
      onPrivText(payload, len);
      break;
    case WStype_ERROR:
      Serial.printf("  priv ws error: %.*s\n", static_cast<int>(len), payload);
      break;
    default:
      break;
  }
}

void onPub(WStype_t type, uint8_t *payload, size_t len) {
  switch (type) {
    case WStype_CONNECTED:
      g_pub_up = true;
      Serial.println("  pub ws connected");
      heapLine("public socket up");
      subscribePublic();
      break;
    case WStype_DISCONNECTED:
      g_pub_up = false;
      Serial.println("  pub ws DISCONNECTED");
      break;
    case WStype_TEXT: {
      ++g_n.pub_text;
      // Cheap classification is enough here; m25 did the real parsing.
      if (strstr(reinterpret_cast<const char *>(payload), "\"ticker\"") != nullptr) {
        ++g_n.pub_ticker;
      } else if (strstr(reinterpret_cast<const char *>(payload), "\"heartbeat\"") != nullptr) {
        ++g_n.pub_heartbeat;
      }
      (void)len;
      break;
    }
    default:
      break;
  }
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m26 private WebSocket v2 ===");
  if (!i2c_bus::begin() || !ch422g::begin() || !rtc::begin()) {
    fail("bus/expander/RTC bring-up failed");
    return;
  }
  const bool card = sdcard::begin();
  const bool loaded = card && config_store::load();
  sdcard::end();
  if (!loaded || !config_store::haveWifi()) {
    fail(card ? config_store::lastError() : sdcard::lastError());
    return;
  }
  if (!config_store::haveApiCredentials()) {
    fail("no api_key/api_secret on the card — the private socket needs them");
    return;
  }
  net_wifi::Config w;
  w.ssid = config_store::values().wifi_ssid;
  w.password = config_store::values().wifi_pass;
  if (!net_wifi::begin(w)) {
    fail(net_wifi::lastError());
    return;
  }
  Serial.printf("  wifi           %s\n", net_wifi::ipAddress());
  if (!time_sync::syncSntp(15000) || !nonce::begin()) {
    fail("SNTP or nonce bring-up failed");
    return;
  }
  heapLine("wifi + sntp");

  const size_t bundle = static_cast<size_t>(x509_bundle_end - x509_bundle_start);
  g_pub.onEvent(onPub);
  g_pub.setReconnectInterval(5000);
  g_pub.beginSslWithBundle("ws.kraken.com", 443, "/v2", x509_bundle_start, bundle, nullptr);

  g_priv.onEvent(onPriv);
  g_priv.setReconnectInterval(5000);
  g_priv.beginSslWithBundle("ws-auth.kraken.com", 443, "/v2", x509_bundle_start, bundle, nullptr);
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
  g_pub.loop();
  g_priv.loop();

  const uint32_t s = millis() / 1000;
  if (!g_forced_drop && s >= RECONNECT_AT_S && g_priv_up) {
    g_forced_drop = true;
    Serial.printf("  [%3lus] forcing a private-socket drop to exercise reconnect + token refresh\n",
                  static_cast<unsigned long>(s));
    g_priv.disconnect();
  }

  if (millis() - last >= 10000) {
    last = millis();
    Serial.println();
    Serial.printf("  [%3lus] pub %s (ticker %u, hb %u)  priv %s (connects %u, hb %u, "
                  "snapshots %u, updates %u, other %u, parse-fail %u)  tokens %u\n",
                  static_cast<unsigned long>(s), g_pub_up ? "up" : "DOWN",
                  g_n.pub_ticker, g_n.pub_heartbeat, g_priv_up ? "up" : "DOWN",
                  g_n.priv_connects, g_n.priv_heartbeat, g_n.snapshots, g_n.updates,
                  g_n.other, g_n.parse_fail, g_tokens_fetched);
    heapLine("steady");
    Serial.printf("  [state] %s\n", g_ok ? "ok" : "FAIL");
  }
  delay(2);
}
