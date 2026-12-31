// m27 — the UI, and the measurement that comes before it.
//
// Everything at once for the first time: display + touch + LVGL (m20, with
// the 10-line buffers m21 forced), WiFi (m21), card config (m22), SNTP and
// nonce (m23), the signed token call (m24), both sockets (m25, m26), and
// two screens on top. m26 estimated the worst case near 35 KB of internal
// RAM; this run measures it. That number is reported before anything is
// said about how the screens look.
//
// The token is fetched before the private socket exists and again on its
// DISCONNECTED event (app/account.h), so the peak is two TLS sessions, not
// the three m26 saw. Whether that lever paid off is visible in the
// low-water figure below.
//
// Serial never carries a balance. The glass does; that is the product.

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>
#include <string.h>

#include "app/account.h"
#include "app/market.h"
#include "app/net_task.h"
#include "app/ui.h"
#include "drivers/config_store.h"
#include "drivers/display_rgb.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/lvgl_port.h"
#include "drivers/net_wifi.h"
#include "drivers/nonce.h"
#include "drivers/rtc_pcf85063.h"
#include "drivers/sdcard.h"
#include "drivers/time_sync.h"
#include "drivers/touch_gt911.h"

namespace {

bool g_ok = true;
bool g_net = false;
bool g_valuation_added = false;

void heapLine(const char *stage) {
  Serial.printf("  heap %-22s internal %7u free, largest %7u, low-water %7u\n",
                stage,
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(
                    heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(
                    heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
}
void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m27 UI ===");
  heapLine("boot");
  if (!i2c_bus::begin() || !ch422g::begin() || !rtc::begin()) {
    fail("bus/expander/RTC bring-up failed");
    return;
  }
  const bool card = sdcard::begin();
  const bool loaded = card && config_store::load();
  sdcard::end();
  if (!loaded) {
    fail(card ? config_store::lastError() : sdcard::lastError());
    return;
  }
  const config_store::Values &cfg = config_store::values();

  display::Config dcfg;
  dcfg.num_fbs = 2;  // double buffering: see lvgl_port::Config::direct_double
  if (!display::begin(dcfg) || !touch::begin()) {
    fail("display or touch failed");
    return;
  }
  lvgl_port::Config lcfg;
  lcfg.direct_double = true;
  if (!lvgl_port::begin(lcfg) || !ui::begin(cfg.fiat)) {
    fail("LVGL or UI failed");
    return;
  }
  for (uint8_t i = 0; i < cfg.watch_count; ++i) {
    market::addSymbol(cfg.watch[i]);
  }
  ui::refresh();
  lvgl_port::handler();
  display::setBacklight(true);
  heapLine("display+lvgl+ui");

#ifdef M27_NO_NET
  // Isolation build: everything except the network. If the panel stays
  // clean for minutes here and not with the network up, the trigger is
  // network activity on core 0, not the display path.
  Serial.println("  M27_NO_NET: network left off on purpose");
  return;
#endif
  if (!config_store::haveWifi()) {
    fail("no WiFi credentials — showing the empty UI");
    return;
  }
  net_wifi::Config w;
  w.ssid = cfg.wifi_ssid;
  w.password = cfg.wifi_pass;
  if (!net_wifi::begin(w)) {
    fail(net_wifi::lastError());
    return;
  }
  time_sync::seedFromRtc();
  if (!time_sync::syncSntp(15000) || !nonce::begin()) {
    fail("SNTP or nonce failed");
    return;
  }
  heapLine("wifi+sntp");

  // Sockets and the token call live on core 0 from here on; this task
  // keeps LVGL and touch. See app/net_task.h for why.
  const bool acct = config_store::haveApiCredentials();
  if (!acct) {
    Serial.println("  no API credentials — market screen only");
  }
  if (!net_task::begin(cfg.api_key, cfg.api_secret, acct)) {
    fail("net task did not start");
    return;
  }
  g_net = true;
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
  static uint32_t last_refresh = 0;
  static uint32_t last_report = 0;
  static bool pub_was_up = false, priv_was_up = false;

  // Touch is sampled inside the handler, so the LONGEST single pass is
  // what decides whether touch feels dead. Tracked per report window.
  static uint32_t passes = 0, pass_max_ms = 0, pass_sum_ms = 0;
  const uint32_t t0 = millis();
  const uint32_t flushes_before = lvgl_port::flushCount();
  lvgl_port::handler();
  const uint32_t dt = millis() - t0;
  ++passes;
  // A slow pass is the thing that starves the panel's bounce refill, so
  // say WHAT it drew: the flush rectangles of this pass alone.
  if (dt > 80) {
    lvgl_port::FlushArea a[lvgl_port::FLUSH_HISTORY];
    const size_t n = lvgl_port::recentFlushes(a, lvgl_port::FLUSH_HISTORY);
    const uint32_t in_pass = lvgl_port::flushCount() - flushes_before;
    const size_t show = in_pass < n ? in_pass : n;
    Serial.printf("  [%3lus] SLOW PASS %u ms, %u flush(es):",
                  static_cast<unsigned long>(millis() / 1000), static_cast<unsigned>(dt),
                  static_cast<unsigned>(in_pass));
    for (size_t i = n - show; i < n; ++i) {
      Serial.printf(" [%d,%d-%d,%d]", a[i].x1, a[i].y1, a[i].x2, a[i].y2);
    }
    Serial.println();
  }
  pass_sum_ms += dt;
  if (dt > pass_max_ms) {
    pass_max_ms = dt;
  }
  if (g_net) {
    if (market::connected() && !pub_was_up) {
      heapLine("market socket up");
    }
    if (account::connected() && !priv_was_up) {
      heapLine("account socket up");
    }
    pub_was_up = market::connected();
    priv_was_up = account::connected();
    if (!g_valuation_added && account::haveSnapshot()) {
      char syms[account::MAX_ASSETS][16];
      const int n = ui::valuationSymbols(syms, account::MAX_ASSETS);
      for (int i = 0; i < n; ++i) {
        market::addSymbol(syms[i]);
      }
      g_valuation_added = true;
      Serial.printf("  snapshot: %u assets, %d valuation pair(s) added\n",
                    static_cast<unsigned>(account::count()), n);
    }
  }
  if (millis() - last_refresh >= 1000) {
    last_refresh = millis();
    ui::refresh();
  }
  // Flicker diagnostics: which rectangles keep getting flushed while the
  // screen is supposedly idle. First minute only, every 5 s.
  static uint32_t last_areas = 0;
  if (millis() < 120000 && millis() - last_areas >= 5000) {
    last_areas = millis();
    lvgl_port::FlushArea a[lvgl_port::FLUSH_HISTORY];
    const size_t n = lvgl_port::recentFlushes(a, lvgl_port::FLUSH_HISTORY);
    int cx, tx, ty;
    ui::scrollDiag(&cx, &tx, &ty);
    Serial.printf("  [%3lus] scroll content_x %d table_x %d table_y %d | last %u flush areas:",
                  static_cast<unsigned long>(millis() / 1000), cx, tx, ty,
                  static_cast<unsigned>(n));
    for (size_t i = 0; i < n; ++i) {
      Serial.printf(" [%d,%d-%d,%d]", a[i].x1, a[i].y1, a[i].x2, a[i].y2);
    }
    Serial.println();
  }
  if (millis() - last_report >= 10000) {
    last_report = millis();
    Serial.printf("  [%3lus] market %s hb %u ms  account %s hb %u ms snapshot %s "
                  "tokens %u reconnects %u/%u  symbols %u  flushes %u\n",
                  static_cast<unsigned long>(millis() / 1000),
                  market::connected() ? "up" : "DOWN",
                  static_cast<unsigned>(market::heartbeatAgeMs()),
                  account::connected() ? "up" : "DOWN",
                  static_cast<unsigned>(account::heartbeatAgeMs()),
                  account::haveSnapshot() ? "yes" : "no", account::tokensFetched(),
                  market::reconnects(), account::reconnects(),
                  static_cast<unsigned>(market::count()), lvgl_port::flushCount());
    heapLine("steady");
    Serial.printf("  lvgl handler: %u passes, max %u ms, avg %.1f ms | frames presented %u, "
                  "vsync timeouts %u, panel vsync %u, writeback fails %u | "
                  "max vsync gap %.1f ms, nvs writes %u\n",
                  static_cast<unsigned>(passes), static_cast<unsigned>(pass_max_ms),
                  passes ? static_cast<double>(pass_sum_ms) / passes : 0.0,
                  static_cast<unsigned>(lvgl_port::presentCount()),
                  static_cast<unsigned>(lvgl_port::presentTimeouts()),
                  static_cast<unsigned>(display::vsyncCount()),
                  static_cast<unsigned>(lvgl_port::writebackFailures()),
                  display::vsyncGapMaxUs(true) / 1000.0,
                  static_cast<unsigned>(nonce::flashWrites()));
    passes = 0; pass_max_ms = 0; pass_sum_ms = 0;
    {
      uint32_t reads, pressed;
      int32_t tx, ty;
      lvgl_port::touchStats(&reads, &pressed, &tx, &ty, true);
      Serial.printf("  touch: %u polls, %u pressed, last %ld,%ld\n",
                    static_cast<unsigned>(reads), static_cast<unsigned>(pressed),
                    static_cast<long>(tx), static_cast<long>(ty));
    }
    if (account::lastError()[0] != '\0') {
      Serial.printf("  account error: %s\n", account::lastError());
    }
    Serial.printf("  [state] %s\n", g_ok ? "ok" : "FAIL");
  }
  delay(2);
}
