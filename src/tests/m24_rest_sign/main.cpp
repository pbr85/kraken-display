// m24 — the Kraken REST signature, then one real private call.
//
// Order matters: sign() is first checked against the example Kraken
// publishes in its authentication guide (key, nonce, path, POST data and
// the expected API-Sign, all verbatim from the docs). That check needs no
// network and no real key, so a wrong byte order or a hex-vs-raw slip fails
// here on the bench instead of as a cryptic EAPI:Invalid signature from the
// live account after a TLS round trip.
//
// Only then: credentials from the card (m22), WiFi, SNTP (m23, so the nonce
// sits at the clock), and POST /0/private/Balance.
//
// **The balance is not printed.** The reply is the user's portfolio, and a
// serial log ends up in places a portfolio should not. What is reported is
// the HTTP status, Kraken's error array, and how many assets came back.
// Build with -DM24_SHOW_BALANCES to see the body on your own terminal.

#include <Arduino.h>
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

namespace {

bool g_ok = true;
char g_summary[160] = "not run";

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

// Kraken's published example, verbatim. The private key here is the docs'
// throwaway, not anyone's real secret.
constexpr const char *VEC_SECRET =
    "kQH5HW/8p1uGOVjbgWA7FunAmGO8lsSUXNsu3eow76sz84Q18fWxnyRzBHCd3pd5nE9qa99HAZtuZuj6F1huXg==";
constexpr const char *VEC_PATH = "/0/private/AddOrder";
constexpr uint64_t VEC_NONCE = 1616492376594ULL;
constexpr const char *VEC_POST =
    "nonce=1616492376594&ordertype=limit&pair=XBTUSD&price=37500&type=buy&volume=1.25";
constexpr const char *VEC_EXPECT =
    "4/dpxb3iT4tp/ZCVEwSnEsLxx0bqyhLpdfOpc6fn7OR8+UClSV5n9E6aSS8MPtnRfp32bAb0nmbRn6H8ndwLUQ==";

bool selfTest() {
  Serial.println("-- signature against Kraken's published vector --");
  char sig[89];
  if (!kraken_rest::sign(VEC_SECRET, VEC_PATH, VEC_NONCE, VEC_POST, sig,
                         sizeof(sig))) {
    fail(kraken_rest::lastError());
    return false;
  }
  const bool match = strcmp(sig, VEC_EXPECT) == 0;
  Serial.printf("  computed   %s\n  expected   %s\n  verdict    %s\n", sig,
                VEC_EXPECT, match ? "MATCH" : "MISMATCH");
  if (!match) {
    fail("signature does not match the docs' vector — do not go live");
  }
  // A changed nonce must change the signature; a scheme that ignored the
  // nonce would pass the vector and still be wrong.
  char sig2[89];
  kraken_rest::sign(VEC_SECRET, VEC_PATH, VEC_NONCE + 1, VEC_POST, sig2,
                    sizeof(sig2));
  Serial.printf("  nonce+1    %s\n",
                strcmp(sig, sig2) != 0 ? "changes the signature (good)"
                                       : "SAME SIGNATURE — nonce ignored");
  if (strcmp(sig, sig2) == 0) {
    fail("nonce does not affect the signature");
  }
  return match;
}

// Counts "key":"value" pairs inside "result":{...}. A heuristic, adequate
// for Balance, whose result is a flat object of asset:amount strings.
int countAssets(const char *body) {
  const char *r = strstr(body, "\"result\":{");
  if (r == nullptr) {
    return 0;
  }
  int n = 0;
  for (const char *p = r; *p != '\0' && *p != '}'; ++p) {
    if (p[0] == '"' && p[1] == ':' && p[2] == '"') {
      ++n;
    }
  }
  return n;
}

void liveBalance() {
  Serial.println();
  Serial.println("-- live: POST /0/private/Balance --");
  if (!sdcard::begin()) {
    fail(sdcard::lastError());
    return;
  }
  const bool loaded = config_store::load();
  sdcard::end();  // released before WiFi; see the SD_CS hazard in SPEC
  if (!loaded) {
    fail(config_store::lastError());
    return;
  }
  if (!config_store::haveWifi()) {
    fail("no WiFi credentials in /sd/kraken.conf");
    return;
  }
  if (!config_store::haveApiCredentials()) {
    Serial.println("  no api_key/api_secret on the card — skipping the live call");
    snprintf(g_summary, sizeof(g_summary), "vector ok; live call skipped (no key)");
    return;
  }

  net_wifi::Config w;
  w.ssid = config_store::values().wifi_ssid;
  w.password = config_store::values().wifi_pass;
  if (!net_wifi::begin(w)) {
    fail(net_wifi::lastError());
    return;
  }
  Serial.printf("  wifi       %s\n", net_wifi::ipAddress());
  if (!time_sync::syncSntp(15000)) {
    fail(time_sync::lastError());
    return;
  }
  if (!nonce::begin()) {
    fail(nonce::lastError());
    return;
  }

  static char body[2048];
  kraken_rest::Response r;
  const bool sent = kraken_rest::privatePost(
      config_store::values().api_key, config_store::values().api_secret,
      "/0/private/Balance", nullptr, body, sizeof(body), &r);
  // The secret has done its job for this run.
  config_store::clearSecrets();

  if (!sent) {
    fail(kraken_rest::lastError());
    return;
  }
  Serial.printf("  http       %d\n", r.http_status);
  Serial.printf("  kraken     %s\n",
                r.kraken_error ? r.error : "no error — request accepted");
  Serial.printf("  body       %u bytes%s\n", static_cast<unsigned>(r.body_len),
                r.body_truncated ? " (truncated)" : "");
  if (r.kraken_error) {
    fail("Kraken rejected the call — see the error above");
    snprintf(g_summary, sizeof(g_summary), "vector ok; live rejected: %s", r.error);
    return;
  }
  const int assets = countAssets(body);
  Serial.printf("  assets     %d in the result (values deliberately not shown)\n",
                assets);
#ifdef M24_SHOW_BALANCES
  Serial.printf("  body       %s\n", body);
#endif
  memset(body, 0, sizeof(body));
  snprintf(g_summary, sizeof(g_summary),
           "vector ok; live Balance accepted, %d assets", assets);
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m24 Kraken REST signature ===");
  if (!selfTest()) {
    snprintf(g_summary, sizeof(g_summary), "VECTOR MISMATCH — nothing went live");
    return;
  }
  if (!i2c_bus::begin() || !ch422g::begin() || !rtc::begin()) {
    fail("bus/expander/RTC bring-up failed");
    return;
  }
  liveBalance();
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
  Serial.println();
  Serial.printf("  RESULT: %s — %s\n", g_ok ? "ok" : "FAIL", g_summary);
}

void loop() {
  static uint32_t last = 0;
  if (millis() - last >= 15000) {
    last = millis();
    // The vector check is repeated, not just its verdict: it is a pure
    // function of published constants, so re-running it costs nothing and
    // means anyone attaching later sees the computed signature itself. The
    // live call is NOT repeated — rate limits, and the secret is gone.
    selfTest();
    Serial.printf("  [state] %s — %s\n", g_ok ? "ok" : "FAIL", g_summary);
  }
  delay(50);
}
