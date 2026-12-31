#include "account.h"

#include <Arduino.h>
#include <WebSocketsClient.h>
#include <cJSON.h>
#include <string.h>

#include "drivers/kraken_rest.h"
#include "net_task.h"

extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace account {
namespace {

WebSocketsClient g_ws;
const char *g_key = nullptr;
const char *g_secret = nullptr;
char g_token[128] = "";
bool g_token_ok = false;
bool g_up = false;
bool g_snapshot = false;
uint32_t g_connects = 0;
uint32_t g_tokens = 0;
uint32_t g_updates = 0;
uint32_t g_last_hb_ms = 0;
uint32_t g_retry_at_ms = 0;
volatile bool g_drop = false;
uint32_t g_backoff_ms = 0;        // current wait after a failed token fetch
uint32_t g_backoff_until_ms = 0;  // millis() before which no fetch is attempted
constexpr uint32_t BACKOFF_MIN_MS = 5000;
constexpr uint32_t BACKOFF_MAX_MS = 300000;
char g_err[96] = "";
Balance g_bal[MAX_ASSETS];
size_t g_count = 0;
size_t g_dropped = 0;  // assets that do not fit: see noteDropped()
// The names behind g_dropped. A snapshot names each asset once, but updates
// name one on every transaction, so without the names an asset that does not
// fit would be counted again with each of its trades.
constexpr size_t MAX_DROPPED_NAMES = 16;
char g_dropped_name[MAX_DROPPED_NAMES][sizeof(Balance::asset)];
uint32_t g_assets_version = 0;

const char *str(const cJSON *o, const char *k) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
  return cJSON_IsString(v) ? v->valuestring : "";
}
double num(const cJSON *o, const char *k) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
  return cJSON_IsNumber(v) ? v->valuedouble : 0.0;
}

// Exponential backoff on failure: a revoked key or a long outage must not
// turn into a token request every 5 s (the library's reconnect interval),
// which is twelve a minute against Kraken's rate limit. 5 s doubling to
// 5 min; reset on success.
bool fetchToken() {
  if (millis() < g_backoff_until_ms) {
    return false;
  }
  uint32_t expires = 0;
  g_token_ok = kraken_rest::getWebSocketsToken(g_key, g_secret, g_token,
                                               sizeof(g_token), &expires);
  if (g_token_ok) {
    ++g_tokens;
    g_err[0] = '\0';
    g_backoff_ms = 0;
  } else {
    g_backoff_ms = g_backoff_ms == 0 ? BACKOFF_MIN_MS
                                     : (g_backoff_ms * 2 > BACKOFF_MAX_MS ? BACKOFF_MAX_MS : g_backoff_ms * 2);
    g_backoff_until_ms = millis() + g_backoff_ms;
    snprintf(g_err, sizeof(g_err), "token: %s (next try in %lu s)", kraken_rest::lastError(),
             static_cast<unsigned long>(g_backoff_ms / 1000));
  }
  return g_token_ok;
}

// The table keeps 11 characters of a name, so every comparison is made on
// the name cut the same way; an uncut one would never match its own entry.
void cutName(char *out, const char *asset) {
  strncpy(out, asset, sizeof(Balance::asset) - 1);
  out[sizeof(Balance::asset) - 1] = '\0';
}

// An asset g_bal has no room for: not held here, so not valued - but
// counted, once, so the total can say that it is incomplete instead of
// looking exact. Beyond MAX_DROPPED_NAMES a snapshot still counts every
// asset (it lists each once); an update cannot tell a new one from a
// counted one any more and counts nothing.
void noteDropped(const char *name, bool from_snapshot) {
  const size_t named = g_dropped < MAX_DROPPED_NAMES ? g_dropped : MAX_DROPPED_NAMES;
  if (!from_snapshot) {
    for (size_t i = 0; i < named; ++i) {
      if (strcmp(g_dropped_name[i], name) == 0) {
        return;
      }
    }
    if (g_dropped >= MAX_DROPPED_NAMES) {
      return;
    }
  }
  if (g_dropped < MAX_DROPPED_NAMES) {
    strcpy(g_dropped_name[g_dropped], name);
  }
  ++g_dropped;
}

void applySnapshot(const cJSON *data) {
  net_task::Lock lock;
  g_count = 0;
  g_dropped = 0;
  const cJSON *item;
  cJSON_ArrayForEach(item, data) {
    char name[sizeof(Balance::asset)];
    cutName(name, str(item, "asset"));
    if (g_count >= MAX_ASSETS) {
      noteDropped(name, true);
      continue;
    }
    Balance &b = g_bal[g_count];
    strcpy(b.asset, name);
    b.balance = num(item, "balance");
    ++g_count;
  }
  g_snapshot = true;
  // Every snapshot, not only one that differs: after a reconnect it may hold
  // an asset bought while the socket was down, and telling whether it does
  // costs more than letting the reader add pairs that are already there.
  ++g_assets_version;
}

// An update is a list of ledger entries. Each carries the asset's new total
// in "balance" - "the total amount of this asset held in account" in
// Kraken's description of the v2 balances channel (read 2026-12-28), next to
// "amount", the change, and the wallet the entry belongs to. So the wallet
// fields are not looked at and "balance" replaces what is held. Not checked
// against an account with an earn wallet: if "balance" were per wallet
// there, the figure would be wrong until the next snapshot.
void applyUpdate(const cJSON *data) {
  net_task::Lock lock;
  const cJSON *item;
  cJSON_ArrayForEach(item, data) {
    ++g_updates;
    char name[sizeof(Balance::asset)];
    cutName(name, str(item, "asset"));
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(item, "balance");
    // Without a name or a number there is nothing to apply; reading the
    // missing number as 0 would empty the asset on the glass.
    if (name[0] == '\0' || !cJSON_IsNumber(v)) {
      continue;
    }
    size_t i = 0;
    while (i < g_count && strcmp(g_bal[i].asset, name) != 0) {
      ++i;
    }
    if (i < g_count) {
      g_bal[i].balance = v->valuedouble;
      continue;
    }
    // Not in the snapshot: acquired while running. Until 2026-12-28 this
    // update was dropped and the asset stayed invisible until a reset.
    // Nothing held (bought and sold again, a fee entry) makes no row.
    if (!(v->valuedouble > 0.0)) {
      continue;
    }
    if (g_count >= MAX_ASSETS) {
      noteDropped(name, false);
      continue;
    }
    strcpy(g_bal[g_count].asset, name);
    g_bal[g_count].balance = v->valuedouble;
    ++g_count;
    ++g_assets_version;
  }
}

void onText(const uint8_t *payload, size_t len) {
  cJSON *root = cJSON_ParseWithLength(reinterpret_cast<const char *>(payload), len);
  if (root == nullptr) {
    return;
  }
  const char *channel = str(root, "channel");
  const char *method = str(root, "method");
  if (method[0] != '\0') {
    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "success"))) {
      // Most likely an expired or bad token. Drop the socket; DISCONNECTED
      // fetches a fresh one — but not in a tight loop if the key is bad.
      snprintf(g_err, sizeof(g_err), "%s rejected: %.60s", method, str(root, "error"));
      g_token_ok = false;
      g_retry_at_ms = millis() + 30000;
    }
  } else if (strcmp(channel, "heartbeat") == 0) {
    g_last_hb_ms = millis();
  } else if (strcmp(channel, "balances") == 0) {
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (strcmp(str(root, "type"), "snapshot") == 0) {
      applySnapshot(data);
    } else {
      applyUpdate(data);
    }
  }
  cJSON_Delete(root);
}

void onEvent(WStype_t type, uint8_t *payload, size_t len) {
  switch (type) {
    case WStype_CONNECTED: {
      ++g_connects;
      g_up = true;
      if (!g_token_ok) {
        // No token (fetch failed or in backoff): do not subscribe with a
        // stale one. Drop the socket when the backoff ends so the
        // DISCONNECTED path fetches again.
        g_retry_at_ms = g_backoff_until_ms > millis() ? g_backoff_until_ms : millis() + BACKOFF_MIN_MS;
        break;
      }
      char msg[256];
      snprintf(msg, sizeof(msg),
               "{\"method\":\"subscribe\",\"params\":{\"channel\":\"balances\","
               "\"token\":\"%s\"}}",
               g_token);
      g_ws.sendTXT(msg);
      break;
    }
    case WStype_DISCONNECTED:
      g_up = false;
      // The socket's memory is free now. Refresh the token here, before the
      // library reconnects, so the REST session never overlaps this one.
      // fetchToken() itself honours the backoff.
      fetchToken();
      break;
    case WStype_TEXT:
      onText(payload, len);
      break;
    default:
      break;
  }
}

}  // namespace

void begin(const char *api_key, const char *secret_b64) {
  g_key = api_key;
  g_secret = secret_b64;
  fetchToken();  // before the socket exists — see the header
  g_ws.onEvent(onEvent);
  g_ws.setReconnectInterval(5000);
  g_ws.beginSslWithBundle("ws-auth.kraken.com", 443, "/v2", x509_bundle_start,
                          static_cast<size_t>(x509_bundle_end - x509_bundle_start),
                          nullptr);
}

void loop() {
  if (g_drop) {
    g_drop = false;
    g_ws.disconnect();  // on this task, the socket's owner
  }
  g_ws.loop();
  // A rejected subscribe leaves the socket up but useless. After the
  // backoff, drop it so the reconnect path fetches a fresh token.
  if (g_up && !g_token_ok && g_retry_at_ms != 0 && millis() >= g_retry_at_ms) {
    g_retry_at_ms = 0;
    g_ws.disconnect();
  }
}

bool connected() { return g_up; }
bool haveSnapshot() { return g_snapshot; }
uint32_t heartbeatAgeMs() {
  return g_last_hb_ms == 0 ? UINT32_MAX : millis() - g_last_hb_ms;
}
uint32_t tokensFetched() { return g_tokens; }
uint32_t reconnects() { return g_connects > 0 ? g_connects - 1 : 0; }
uint32_t updatesSeen() { return g_updates; }
const char *lastError() { return g_err; }
void requestDrop() { g_drop = true; }
size_t count() { return g_count; }
size_t dropped() { return g_dropped; }
uint32_t assetsVersion() { return g_assets_version; }
const Balance *at(size_t i) { return i < g_count ? &g_bal[i] : nullptr; }

}  // namespace account
