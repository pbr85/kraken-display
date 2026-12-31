// m29 — soak with provoked faults, on the m28 product stack, with the
// observation protocol shown on the glass and answered with Yes / No.
//
// Schedule (seconds after boot):
//   120  WiFi.disconnect()  -> both sockets die; the account's DISCONNECTED
//        handler tries a token fetch with no network and must cope
//   150  WiFi.reconnect()   -> sockets rebuild, fresh token, resubscribe
//   240, 300, 360, 420, 480  private socket dropped on its own task: five
//        reconnects, five token calls a minute apart — m26's suspect for
//        heap fragmentation, measured by the largest free block after each
//   570  public socket dropped once — its reconnect path had never run
// Everything else is the m28 product loop and its 10 s reports.
//
// Product mode: alarms from the card. With -DM28_SELFTEST, two alarms are
// derived from the first live price so that both fire at once — one per
// output — the isolated inputs are read back through the m19 loopback
// bridges, the alarms are acknowledged after 20 s, and the inputs are read
// again. That exercises fire, latch, drive, acknowledge and release without
// waiting for a market to cross anything.
//
// (Below: the m27 glue, unchanged except where marked m28.)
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
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>
#include <string.h>
#include <time.h>

#include "app/account.h"
#include "app/alarms.h"
#include "app/market.h"
#include "app/net_task.h"
#include "app/ui.h"
#include "board_pins.h"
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

// m29: defined below run(), used inside it.
void buildObservationPanel();
void soakStep();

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
  if (loaded && !config_store::loadAlarmsFile()) {
    Serial.printf("  alarms.conf: %s\n", config_store::lastError());
  }
  sdcard::end();
  if (!loaded) {
    fail(card ? config_store::lastError() : sdcard::lastError());
    return;
  }
  const config_store::Values &cfg = config_store::values();
  time_sync::setZone(cfg.timezone);  // display only; everything else stays UTC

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
  alarms::begin(cfg);  // m28
  Serial.printf("  alarms loaded: %u\n", static_cast<unsigned>(alarms::count()));
  buildObservationPanel();  // m29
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
  if (cfg.watch_count > 0) {
    net_task::setChart(cfg.watch[0], cfg.chart_interval);  // 720 candles at the card's interval
  }
  if (!net_task::begin(cfg.api_key, cfg.api_secret, acct)) {
    fail("net task did not start");
    return;
  }
  g_net = true;
}

#ifdef M28_SELFTEST
// One input read costs a ~1.3 ms bus-wide direction flip (m12); here it is
// a handful of deliberate reads, never a poll.
void readbackInputs(const char *when) {
  uint8_t pins = 0;
  const bool ok = ch422g::readPins(&pins);
  Serial.printf("  [selftest] %-22s DO0=%d DO1=%d -> DI0=%d DI1=%d %s\n", when,
                alarms::outputAsserted(0), alarms::outputAsserted(1),
                (pins >> board::EXIO_DI0) & 1, (pins >> board::EXIO_DI1) & 1,
                ok ? "" : "(read FAILED)");
}

void selfTestStep() {
  static int phase = 0;
  static uint32_t t_fired = 0;
  static uint32_t t_acked = 0;
  const config_store::Values &cfg = config_store::values();
  if (phase == 0) {
    double last = 0.0;
    {
      net_task::Lock lock;
      const market::Tick *t = cfg.watch_count ? market::find(cfg.watch[0]) : nullptr;
      if (t != nullptr) {
        last = t->last;
      }
    }
    if (last <= 0.0) {
      return;  // no price yet
    }
    // Both fire on the next evaluation: "above" just under the price on
    // DO0, "below" just over it on DO1.
    alarms::add(cfg.watch[0], true, static_cast<float>(last * 0.999), 0);
    alarms::add(cfg.watch[0], false, static_cast<float>(last * 1.001), 1);
    Serial.printf("  [selftest] %s last %.2f: alarms set above %.2f (DO0) and below %.2f (DO1)\n",
                  cfg.watch[0], last, last * 0.999, last * 1.001);
    phase = 1;
  } else if (phase == 1) {
    if (alarms::firedCount() == 2) {
      t_fired = millis();
      Serial.println("  [selftest] both alarms FIRED — outputs asserted, latched");
      delay(20);
      readbackInputs("after fire");
      phase = 2;
    }
  } else if (phase == 2) {
    if (millis() - t_fired >= 20000 && alarms::firedCount() == 2) {
      alarms::acknowledgeAll();
      t_acked = millis();
      Serial.println("  [selftest] acknowledged (as a banner tap would) — outputs released");
      delay(20);
      readbackInputs("after acknowledge");
      phase = 3;
    } else if (alarms::firedCount() < 2) {
      Serial.println("  [selftest] acknowledged by touch on the banner");
      delay(20);
      readbackInputs("after touch ack");
      t_acked = millis();
      phase = 3;
    }
  } else if (phase == 3 && millis() - t_acked >= 10000) {
    // Price is still past both levels, so both must stay ACKED, not re-fire.
    size_t acked = 0;
    for (size_t i = 0; i < alarms::count(); ++i) {
      acked += alarms::at(i)->state == alarms::State::ACKED;
    }
    Serial.printf("  [selftest] 10 s after ack: %u of 2 still ACKED (must be 2 — no re-fire while the price stays past the level), fired %u\n",
                  static_cast<unsigned>(acked), static_cast<unsigned>(alarms::firedCount()));
    Serial.printf("  [selftest] RESULT: %s\n", (acked == 2 && alarms::firedCount() == 0) ? "ok" : "FAIL");
    phase = 4;
  }
}
#endif

// ---- m29: the observation protocol, on the glass ----------------------
//
// The user asked for this after a day in which "nobody looked at the clock"
// cost hours: each phase of the soak tells the observer on the display what
// to watch for, and two buttons — Yes / No — log the verdict with a
// timestamp. The observation becomes part of the test record instead of a
// question asked afterwards.

struct Phase {
  uint32_t at_s;       // when the phase starts (and its fault fires)
  int fault;           // 0 none, 1 WiFi off, 2 WiFi on, 3 drop private, 4 drop public
  const char *title;
  const char *watch;
};

// Every prompt is phrased so that YES means "all as it should be" — one
// polarity per button. The first version mixed "does it come back?" (Yes =
// good) with "does it flicker?" (Yes = bad) in one phase, and the observer
// rightly asked which one the button answered.
const Phase PHASES[] = {
    {0, 0, "1/8 Baseline  (Yes = all as it should be)",
     "Clock ticks every second, a tab reacts at once, NO flicker, NO bar?"},
    {60, 1, "2/8 WiFi off (40 s)  (Yes = all as it should be)",
     "Clock keeps ticking, touch stays fluid, status line shows wifi DOWN / down?"},
    {100, 2, "3/8 WiFi back  (Yes = all as it should be)",
     "market and account come back in the status line, with NO flicker and NO bar?"},
    {160, 3, "4/8 Private socket dropped  (Yes = all as it should be)",
     "account goes down and comes back live, clock and touch unimpressed, NO flicker?"},
    {220, 3, "5/8 Private socket dropped  (Yes = all as it should be)",
     "As 4/8: just as clean the second time?"},
    {280, 4, "6/8 Public socket dropped  (Yes = all as it should be)",
     "market goes down and comes back live, prices move again afterwards?"},
    {340, 0, "7/8 YOUR TURN: deauth the display at the AP  (Yes = all as it should be)",
     "UI stays usable, it reconnects BY ITSELF, market/account come back?"},
    {520, 0, "8/8 End  (Yes = all as it should be)",
     "Overall as before the test: clock, touch, Chart tab, no artefacts?"},
};
constexpr int N_PHASES = sizeof(PHASES) / sizeof(PHASES[0]);

int g_phase = -1;
int8_t g_answer[N_PHASES];  // -1 unanswered, 0 no, 1 yes
uint32_t g_answer_at[N_PHASES];
lv_obj_t *g_obs_panel = nullptr;
lv_obj_t *g_obs_title = nullptr;
lv_obj_t *g_obs_text = nullptr;
lv_obj_t *g_obs_yes = nullptr;
lv_obj_t *g_obs_no = nullptr;

void logAnswer(int phase, int8_t ans) {
  g_answer[phase] = ans;
  g_answer_at[phase] = millis() / 1000;
  Serial.printf("  [OBS] %3lus  phase %-42s -> %s\n",
                static_cast<unsigned long>(g_answer_at[phase]), PHASES[phase].title,
                ans ? "YES" : "NO");
  lv_obj_add_state(ans ? g_obs_yes : g_obs_no, LV_STATE_DISABLED);
  lv_obj_add_state(ans ? g_obs_no : g_obs_yes, LV_STATE_DISABLED);
}
void onYes(lv_event_t *) { if (g_phase >= 0 && g_answer[g_phase] < 0) logAnswer(g_phase, 1); }
void onNo(lv_event_t *) { if (g_phase >= 0 && g_answer[g_phase] < 0) logAnswer(g_phase, 0); }

lv_obj_t *makeButton(lv_obj_t *parent, const char *txt, lv_color_t color, lv_event_cb_t cb, int x) {
  lv_obj_t *b = lv_button_create(parent);
  lv_obj_set_size(b, 96, 56);
  lv_obj_set_pos(b, x, 14);
  lv_obj_set_style_bg_color(b, color, LV_PART_MAIN);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x444444), LV_PART_MAIN | LV_STATE_DISABLED);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, txt);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_24, LV_PART_MAIN);
  lv_obj_center(l);
  return b;
}

void buildObservationPanel() {
  for (int i = 0; i < N_PHASES; ++i) { g_answer[i] = -1; g_answer_at[i] = 0; }
  lv_obj_t *scr = lv_screen_active();
  g_obs_panel = lv_obj_create(scr);
  lv_obj_set_size(g_obs_panel, 800, 90);
  lv_obj_set_pos(g_obs_panel, 0, 56);  // just below the tab bar, over the grids
  lv_obj_set_style_bg_color(g_obs_panel, lv_color_hex(0x1F2A44), LV_PART_MAIN);
  lv_obj_set_style_border_color(g_obs_panel, lv_color_hex(0x9FB3C8), LV_PART_MAIN);
  lv_obj_set_style_border_width(g_obs_panel, 1, LV_PART_MAIN);
  lv_obj_set_style_radius(g_obs_panel, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(g_obs_panel, 8, LV_PART_MAIN);
  lv_obj_remove_flag(g_obs_panel, LV_OBJ_FLAG_SCROLLABLE);
  g_obs_title = lv_label_create(g_obs_panel);
  lv_obj_set_style_text_font(g_obs_title, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_obs_title, lv_color_hex(0xFFD166), LV_PART_MAIN);
  lv_obj_set_pos(g_obs_title, 0, 0);
  lv_obj_set_width(g_obs_title, 560);
  lv_label_set_long_mode(g_obs_title, LV_LABEL_LONG_CLIP);
  g_obs_text = lv_label_create(g_obs_panel);
  lv_obj_set_style_text_font(g_obs_text, &lv_font_montserrat_14, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_obs_text, lv_color_hex(0xE6EDF3), LV_PART_MAIN);
  lv_obj_set_pos(g_obs_text, 0, 28);
  lv_obj_set_width(g_obs_text, 560);
  lv_label_set_long_mode(g_obs_text, LV_LABEL_LONG_WRAP);
  g_obs_yes = makeButton(g_obs_panel, "Yes", lv_color_hex(0x2E7D32), onYes, 578);
  g_obs_no = makeButton(g_obs_panel, "No", lv_color_hex(0xB42318), onNo, 684);
}

void enterPhase(int i) {
  if (g_phase >= 0 && g_answer[g_phase] < 0) {
    Serial.printf("  [OBS] phase %-42s -> (not answered)\n", PHASES[g_phase].title);
  }
  g_phase = i;
  const Phase &p = PHASES[i];
  Serial.printf("  [%3lus] PHASE %s  (largest block: %u)\n", static_cast<unsigned long>(millis() / 1000),
                p.title, static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  lv_label_set_text(g_obs_title, p.title);
  lv_label_set_text(g_obs_text, p.watch);
  lv_obj_remove_state(g_obs_yes, LV_STATE_DISABLED);
  lv_obj_remove_state(g_obs_no, LV_STATE_DISABLED);
  switch (p.fault) {
    case 1: WiFi.disconnect(); break;
    case 2: WiFi.reconnect(); break;
    case 3: account::requestDrop(); break;
    case 4: market::requestDrop(); break;
    default: break;
  }
  if (i == N_PHASES - 1) {
    // Final phase: nothing more is scheduled; print what has been logged so
    // far. The last answer is printed by logAnswer() when it arrives.
    Serial.println("  [OBS] ---- observations so far ----");
    for (int k = 0; k < i; ++k) {
      Serial.printf("  [OBS]   %-44s %s\n", PHASES[k].title,
                    g_answer[k] < 0 ? "-" : (g_answer[k] ? "YES" : "NO"));
    }
  }
}

void soakStep() {
  if (!g_net) {
    return;
  }
  const int next = g_phase + 1;
  if (next < N_PHASES && millis() / 1000 >= PHASES[next].at_s) {
    enterPhase(next);
  }
}

// Night mode: display off inside the card's window of local hours, any
// touch wakes it for 30 s. The board's backlight is on/off only (EXIO2,
// which also drives the panel's DISP), so "dim" is not on offer. LVGL keeps
// rendering meanwhile; what it drew is on the glass the moment DISP returns.
void nightMode() {
  static bool dark = false;
  static uint32_t woke_at = 0;
  const config_store::Values &cfg = config_store::values();
  if (cfg.night_from < 0 || cfg.night_to < 0 || !time_sync::timeKnown()) {
    return;
  }
  const time_t now = time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  const int h = t.tm_hour;
  const bool in_window = cfg.night_from <= cfg.night_to
                             ? (h >= cfg.night_from && h < cfg.night_to)
                             : (h >= cfg.night_from || h < cfg.night_to);  // wraps midnight
  uint32_t reads, pressed;
  int32_t tx, ty;
  lvgl_port::touchStats(&reads, &pressed, &tx, &ty, false);
  static uint32_t last_pressed = 0;
  if (pressed != last_pressed) {
    last_pressed = pressed;
    woke_at = millis();
  }
  const bool want_dark = in_window && (millis() - woke_at > 30000);
  if (want_dark != dark) {
    dark = want_dark;
    display::setBacklight(!dark);
    Serial.printf("  night: display %s\n", dark ? "off" : "on");
  }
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
  soakStep();  // m29
  if (millis() - last_refresh >= 1000) {
    last_refresh = millis();
    alarms::evaluate();  // m28: drives DO0/DO1 from this task only
    ui::refresh();
    nightMode();
#ifdef M28_SELFTEST
    selfTestStep();
#endif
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
      uint32_t lw, lh;
      net_task::lockStats(&lw, &lh, true);
      Serial.printf("  touch: %u polls, %u pressed, last %ld,%ld, longest read %.1f ms | "
                    "lock: max wait %.1f ms, max hold %.1f ms\n",
                    static_cast<unsigned>(reads), static_cast<unsigned>(pressed),
                    static_cast<long>(tx), static_cast<long>(ty),
                    lvgl_port::touchReadMaxUs(true) / 1000.0, lw / 1000.0, lh / 1000.0);
    }
    if (account::lastError()[0] != '\0') {
      Serial.printf("  account error: %s\n", account::lastError());
    }
    Serial.printf("  [state] %s\n", g_ok ? "ok" : "FAIL");
  }
  delay(2);
}
