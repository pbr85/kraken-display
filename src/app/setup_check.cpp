#include "setup_check.h"

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <stdio.h>
#include <string.h>

#include "drivers/kraken_rest.h"
#include "drivers/nonce.h"
#include "drivers/settings_store.h"
#include "drivers/time_sync.h"
#include "history.h"

extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace setup_check {
namespace {

using setup_portal::Step;
using setup_portal::StepState;
using setup_portal::Verdict;

// One public request. Only the start of the body matters: Kraken begins with
// the error array.
bool pricesArrive(const char *symbol) {
  char pair[16];
  history::restPair(symbol, pair, sizeof(pair));
  WiFiClientSecure tls;
  tls.setCACertBundle(x509_bundle_start, static_cast<size_t>(x509_bundle_end - x509_bundle_start));
  tls.setHandshakeTimeout(15);
  if (tls.connect("api.kraken.com", 443) != 1) {
    return false;
  }
  tls.printf("GET /0/public/Ticker?pair=%s HTTP/1.1\r\nHost: api.kraken.com\r\nUser-Agent: waveshare-touch43b\r\n"
             "Connection: close\r\n\r\n",
             pair);
  char tail[12] = "";  // sliding window
  const size_t want = strlen("\"error\":[]");
  bool ok = false;
  const uint32_t t0 = millis();
  while (!ok && millis() - t0 < 10000) {
    if (tls.available() <= 0) {
      if (!tls.connected()) {
        break;
      }
      delay(5);
      continue;
    }
    const int c = tls.read();
    if (c < 0) {
      continue;
    }
    memmove(tail, tail + 1, want - 1);
    tail[want - 1] = static_cast<char>(c);
    ok = memcmp(tail, "\"error\":[]", want) == 0;
  }
  tls.stop();
  return ok;
}

enum class Key : uint8_t { Accepted, Rejected, Unknown };

// Whether an error is about the key. Everything else - rate limit, service
// unavailable - says nothing about it.
bool aboutTheKey(const char *e) {
  return strncmp(e, "EAPI:Invalid key", 16) == 0 || strncmp(e, "EAPI:Invalid signature", 22) == 0 ||
         strncmp(e, "EGeneral:Permission denied", 26) == 0;
}

// Both permissions the product needs, each by the call that needs it.
Key testKey(const char *key, const char *secret, char *why, size_t cap) {
  char scratch[89];
  if (!kraken_rest::sign(secret, "/0/private/Balance", 1, "nonce=1", scratch, sizeof(scratch))) {
    snprintf(why, cap, "the private key is not complete");
    return Key::Rejected;
  }
  static bool nonce_up = false;  // begin() claims a block and a handle
  nonce_up = nonce_up || nonce::begin();
  if (!nonce_up) {
    snprintf(why, cap, "not tested: %s", nonce::lastError());
    return Key::Unknown;
  }
  char body[256];  // the balance: never shown, wiped
  kraken_rest::Response r;
  const bool sent = kraken_rest::privatePost(key, secret, "/0/private/Balance", nullptr, body, sizeof(body), &r);
  settings_store::wipe(body, sizeof(body));
  if (!sent || (r.kraken_error && !aboutTheKey(r.error))) {
    snprintf(why, cap, "not tested: %s", sent ? r.error : "no answer from Kraken");
    return Key::Unknown;
  }
  if (r.kraken_error) {
    const bool perm = strncmp(r.error, "EGeneral", 8) == 0;
    snprintf(why, cap, perm ? "permission \"Query Funds\" is missing" : "Kraken does not accept this key");
    return Key::Rejected;
  }
  if (r.http_status != 200) {
    snprintf(why, cap, "not tested: HTTP %d", r.http_status);
    return Key::Unknown;
  }
  char token[128];
  uint32_t expires = 0;
  const bool got = kraken_rest::getWebSocketsToken(key, secret, token, sizeof(token), &expires);
  settings_store::wipe(token, sizeof(token));
  if (got) {
    snprintf(why, cap, "key accepted");
    return Key::Accepted;
  }
  if (aboutTheKey(kraken_rest::lastError())) {
    snprintf(why, cap, "permission \"WebSocket\" is missing");
    return Key::Rejected;
  }
  snprintf(why, cap, "not tested to the end");
  return Key::Unknown;
}

}  // namespace

Verdict run(const setup_portal::Entry &e, config_store::Values *base, setup_portal::Report report, void (*pump)()) {
  report(Step::Clock, StepState::Running, "asking the internet");
  time_sync::startSntp();
  const uint32_t t0 = millis();
  while (!time_sync::pollSntp() && millis() - t0 < 15000) {
    pump();
  }
  const bool clock = time_sync::source() == time_sync::Source::SNTP;
  report(Step::Clock, clock ? StepState::Ok : StepState::Failed, clock ? "set from the internet" : "no answer");

  const char *pair = base->watch_count > 0 ? base->watch[0] : "BTC/EUR";
  char text[64];
  report(Step::Prices, StepState::Running, pair);
  pump();
  // Without a clock no certificate can be judged, so this would fail for the
  // wrong reason.
  const bool prices = clock && pricesArrive(pair);
  snprintf(text, sizeof(text), prices ? "%s received" : "nothing received for %s", pair);
  report(Step::Prices, prices ? StepState::Ok : StepState::Failed, text);
  pump();

  config_store::Values v = *base;
  memcpy(v.wifi_ssid, e.ssid, sizeof(v.wifi_ssid));
  memcpy(v.wifi_pass, e.pass, sizeof(v.wifi_pass));
  Verdict verdict = Verdict::Ok;
  if (e.key[0] == '\0') {
    report(Step::Account, StepState::Skipped, base->api_key[0] != '\0' ? "your stored key is kept" : "no key, prices only");
  } else {
    report(Step::Account, StepState::Running, "asking Kraken");
    pump();
    Key k = Key::Unknown;
    if (prices) {
      k = testKey(e.key, e.secret, text, sizeof(text));
    } else {
      snprintf(text, sizeof(text), "not tested: no connection to Kraken");
    }
    if (k == Key::Rejected) {
      verdict = Verdict::KeyRejected;
    } else {
      memcpy(v.api_key, e.key, sizeof(v.api_key));
      memcpy(v.api_secret, e.secret, sizeof(v.api_secret));
    }
    report(Step::Account, k == Key::Accepted ? StepState::Ok : (k == Key::Rejected ? StepState::Failed : StepState::Skipped), text);
  }
  if (settings_store::save(v)) {
    *base = v;
  } else {
    verdict = Verdict::NotStored;
  }
  settings_store::wipe(&v, sizeof(v));
  return verdict;
}

}  // namespace setup_check
