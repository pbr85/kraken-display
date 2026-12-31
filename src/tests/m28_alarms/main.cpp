// m28 — price alarms on DO0/DO1, on top of the m27 stack.
//
// Product mode: settings and alarms from flash (m31). With -DM28_SELFTEST, two alarms are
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
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>
#include <string.h>
#include <time.h>

#include "app/account.h"
#include "app/alarms.h"
#include "app/market.h"
#include "app/net_task.h"
#include "app/restore.h"
#include "app/setup_check.h"
#include "app/setup_portal.h"
#include "app/setup_screen.h"
#include "app/kit.h"
#include "app/ui.h"
#include "app/ui_settings.h"
#include "app/boot.h"
#include "app/history.h"
#include "build_info.h"
#include "board_pins.h"
#include "drivers/config_store.h"
#include "drivers/display_rgb.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/lvgl_port.h"
#include "drivers/net_wifi.h"
#include "drivers/nonce.h"
#include "drivers/rtc_pcf85063.h"
#include "drivers/settings_store.h"
#include "drivers/time_sync.h"
#include "drivers/touch_gt911.h"

namespace {

bool g_ok = true;
bool g_net = false;
uint32_t g_valued_version = 0;  // account::assetsVersion() the valuation pairs were last added for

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

// run() can end before the UI exists: a dead bus, a display that does not
// start. loop() then must not touch the UI, the alarms or the network, and -
// since nobody reads a line printed once at boot - keeps saying why.
bool g_lvgl = false;  // LVGL is up: loop() pumps it even when stopped
bool g_ui = false;    // the UI is built: loop() runs the product
char g_stop[200] = "";
void stop(const char *what, const char *detail = nullptr) {
  snprintf(g_stop, sizeof(g_stop), "%s%s%s", what, detail != nullptr ? ": " : "", detail != nullptr ? detail : "");
  fail(g_stop);
}

// "Come up in the setup, or in the restore screen." Survives any reset, not a power cut
// (then it is noise, which is not the magic value). Do not test for
// ESP_RST_SW as well: ESP.restart() out of the running product has come back
// as ESP_RST_WDT (7) every time so far, out of the setup as ESP_RST_SW (3);
// why is not known. Cleared only when
// the screen has been left, so a reset in between changes nothing.
// A restart rather than a jump, so that they run before the feeds,
// the alarms and the radio exist and there is nothing to take down.
constexpr uint32_t RESTORE_MAGIC = 0x52535452;
constexpr uint32_t SETUP_MAGIC = 0x53455450;
constexpr uint32_t ERASE_MAGIC = 0x45524153;
RTC_NOINIT_ATTR uint32_t g_after_restart;
// Says the erase a second time, inverted: what the RTC memory holds after a
// power cut is noise, and this one cannot be cancelled.
RTC_NOINIT_ATTR uint32_t g_erase_check;

void restart(uint32_t then, const char *why) {
  g_after_restart = then;
  Serial.printf("  restarting: %s\n", why);
  delay(50);
  ESP.restart();
}

void requestRestore() { restart(RESTORE_MAGIC, "load from the card"); }
void requestErase() {
  g_erase_check = ~ERASE_MAGIC;
  restart(ERASE_MAGIC, "erase everything");
}
void requestSetup() { restart(SETUP_MAGIC, "phone setup"); }

// The card is touched only here (m31): on a device without settings, or when
// asked for. True once settings are stored and in use.
bool restoreFromCard(const config_store::Values *current, const char *notice) {
  restore::begin(current, notice);
  uint32_t last = millis() - 10000;
  for (;;) {
    lvgl_port::handler();
    const restore::Result r = restore::step();
    if (r != restore::Result::Waiting) {
      Serial.printf("  restore: %s\n", r == restore::Result::Restored ? "settings stored" : "cancelled, settings unchanged");
      return r == restore::Result::Restored;
    }
    if (millis() - last >= 10000) {
      last = millis();
      Serial.printf("  [state] RESTORE - %s\n", restore::stateText());
    }
    delay(5);
  }
}

// Setup from the phone (m32). Ends in a restart, finished or cancelled, so
// that the product never starts on a radio and a heap the setup has used.
// Returns only when a person would rather use the card.
void setupFromPhone(bool have, const char *notice) {
  config_store::Values base = config_store::values();
  if (!have) {
    // Something to look at from the first minute; changed later on the glass.
    static const char *const first[] = {"BTC/EUR", "ETH/EUR", "SOL/EUR"};
    base.watch_count = 0;
    for (const char *w : first) {
      strlcpy(base.watch[base.watch_count++], w, sizeof(base.watch[0]));
    }
  }
  setup_portal::begin(&base, setup_check::run);
  setup_screen::begin(have ? setup_screen::Mode::Change : setup_screen::Mode::FirstStart, notice);
  uint32_t last_ui = 0, last = millis();
  setup_screen::Action want = setup_screen::Action::None;
  while (want == setup_screen::Action::None) {
    lvgl_port::handler();
    if (millis() - last_ui >= 250) {
      last_ui = millis();
      setup_screen::refresh();
    }
    want = setup_screen::takeAction();
    if (want == setup_screen::Action::Open) {
      // The session before may still be closing; then the next tap does it.
      setup_portal::begin(&base, setup_check::run);
      want = setup_screen::Action::None;
    }
    if (millis() - last >= 10000) {
      last = millis();
      const setup_portal::Status s = setup_portal::status();
      Serial.printf("  [state] SETUP - portal state %u, phones %u, pages %u, steps %u/%u/%u/%u, key %s\n",
                    static_cast<unsigned>(s.state), s.phones, static_cast<unsigned>(s.pages),
                    static_cast<unsigned>(s.steps[0].state), static_cast<unsigned>(s.steps[1].state),
                    static_cast<unsigned>(s.steps[2].state), static_cast<unsigned>(s.steps[3].state),
                    s.key_entered ? "set" : "missing");
      heapLine("setup");
      Serial.printf("  panel: gap max %.1f ms, vsync timeouts %u\n", display::vsyncGapMaxUs(true) / 1000.0,
                    static_cast<unsigned>(lvgl_port::presentTimeouts()));
    }
    delay(5);
  }
  settings_store::wipe(&base, sizeof(base));
  setup_portal::end();
  while (setup_portal::running()) {
    lvgl_port::handler();
    delay(5);
  }
  if (want != setup_screen::Action::Card) {
    restart(0, want == setup_screen::Action::Finish ? "setup finished" : "setup cancelled");
  }
}

// Blocks until there are settings to run on: without them there is no network
// and nothing to show. DO0/DO1 are as ch422g::begin() left them, released.
void configure(settings_store::Load loaded, uint32_t asked) {
  static char notice[120] = "";
  const bool have = loaded == settings_store::Load::Ok;
  display::setBacklight(true);
  if (have) {
    if (asked == SETUP_MAGIC) {
      setupFromPhone(true, nullptr);
    } else {
      restoreFromCard(&config_store::values(), "This replaces the settings on the display.");
    }
    return;
  }
  if (loaded != settings_store::Load::Empty) {
    snprintf(notice, sizeof(notice), "Starting without settings: %s.", settings_store::lastError());
  }
  do {
    setupFromPhone(false, notice[0] != '\0' ? notice : nullptr);
  } while (!restoreFromCard(nullptr, "This display has no settings yet."));
}

// The boot screen goes away when the sockets are live, or at this deadline:
// a failed bring-up shows its red stage for a moment and then the UI, which
// is still useful on nothing but the clock.
uint32_t g_boot_deadline = 0;
void bootPump() {
  lvgl_port::handler();
  delay(5);
}
void bootFail(boot::Stage st, const char *what) {
  boot::stage(st, boot::State::Failed, what);
  g_boot_deadline = millis() + 4000;
  fail(what);
}

// ---- network bring-up that survives a late router --------------------------
// Until 2026-12-28 a WiFi or SNTP timeout at boot was final: run() returned,
// the net task never started, and the device sat on its clock until a reset.
// After a power cut the router is routinely slower than this board, so that
// was the normal case, not a corner.
//
// Now the first attempt is what it always was (blocking, the boot screen
// pumped through the wait hooks), and a failure arms this state machine. It
// is stepped once a second from loop() and never blocks: the UI, touch, the
// clock and the alarms' output pass keep running. When WiFi and SNTP are
// both there it calls startNetStack() - the same function the first attempt
// calls - and is done. Sockets stay with the net task; nothing here touches
// one.
enum class NetBoot : uint8_t {
  Off,   // nothing to do: not attempted (no-net build), or a configuration error
  Wifi,  // no lease yet
  Sntp,  // lease, no time yet
  Up,    // startNetStack() ran and the net task owns the rest
  Dead,  // startNetStack() ran and failed on something a retry cannot cure
};
NetBoot g_nb = NetBoot::Off;
uint32_t g_nb_at = 0;       // millis() of the last (re)start in the current state
uint32_t g_nb_wait_ms = 0;  // how long after g_nb_at the next one is due
uint16_t g_nb_tries = 0;    // restarts issued in the current state
char g_nb_note[56] = "";

// 15 s doubling to 2 min. The floor is above a scan-and-associate (the
// first attempt allows 20 s for association plus DHCP); the cap keeps the
// wait after a long outage short compared with the outage.
constexpr uint32_t RETRY_MIN_MS = 15000;
constexpr uint32_t RETRY_MAX_MS = 120000;
uint32_t nextBackoff(uint32_t ms) {
  return ms >= RETRY_MAX_MS / 2 ? RETRY_MAX_MS : ms * 2;
}

void netNote(const char *text) {
  strncpy(g_nb_note, text, sizeof(g_nb_note) - 1);
  g_nb_note[sizeof(g_nb_note) - 1] = '\0';
  ui::setNetNote(g_nb_note);
}

// A failure the retry below will deal with. Not fail(): that latches the
// run's state to FAIL, which would be wrong an hour after the router came
// back. The boot screen still shows the red stage and hands over.
void bootRetry(boot::Stage st, const char *what, NetBoot state) {
  boot::stage(st, boot::State::Failed, what);
  g_boot_deadline = millis() + 4000;
  Serial.printf("  %s - retrying in the background\n", what);
  g_nb = state;
  g_nb_at = millis();
  g_nb_wait_ms = RETRY_MIN_MS;
  g_nb_tries = 0;
  netNote("retrying");
}

// Everything after "WiFi has a lease and SNTP has synced". Called exactly
// once per boot - from run() when the first attempt succeeds, otherwise from
// netRetryStep() - and it always leaves g_nb at Up or Dead, which is what
// keeps a second call from happening.
void startNetStack() {
  const config_store::Values &cfg = config_store::values();
  // Not retried: every way nonce::begin() fails is the local flash (NVS
  // init, open, read or write), which no router coming back changes. A
  // retry would also cost a flash write per attempt once it gets as far as
  // store(), and leak an NVS handle each time open succeeds and a later
  // step fails. A reset is the retry.
  if (!nonce::begin()) {
    g_nb = NetBoot::Dead;
    bootFail(boot::Stage::Time, nonce::lastError());
    netNote("stopped: nonce store failed, needs a reset");
    return;
  }
  boot::stage(boot::Stage::Time, boot::State::Ok, cfg.timezone);
  heapLine("wifi+sntp");

  // Sockets and the token call live on core 0 from here on; this task
  // keeps LVGL and touch. See app/net_task.h for why.
  const bool acct = config_store::haveApiCredentials();
  if (!acct) {
    Serial.println("  no API credentials — market screen only");
  }
  if (cfg.watch_count > 0) {
    net_task::setChart(cfg.watch[0], cfg.chart_interval);
  }
  boot::stage(boot::Stage::History, boot::State::Running, cfg.watch_count > 0 ? cfg.watch[0] : "no pairs");
  if (!acct) {
    boot::stage(boot::Stage::Account, boot::State::Skipped, nullptr);
  }
  if (!net_task::begin(cfg.api_key, cfg.api_secret, acct)) {
    // Out of memory for a 10 KB stack. Not retried either: a second begin()
    // is safe (the mutex is created once), but nothing frees memory here.
    g_nb = NetBoot::Dead;
    bootFail(boot::Stage::History, "net task did not start");
    netNote("stopped: net task did not start, needs a reset");
    return;
  }
  g_nb = NetBoot::Up;
  netNote("");
  g_net = true;
}

void netRetryStep() {
  if (g_nb != NetBoot::Wifi && g_nb != NetBoot::Sntp) {
    return;
  }
  const config_store::Values &cfg = config_store::values();
  const uint32_t now = millis();
  char note[56];
  if (!net_wifi::connected()) {
    if (g_nb == NetBoot::Sntp) {
      Serial.println("  WiFi lost again before the time arrived");
      g_nb = NetBoot::Wifi;
      g_nb_at = now;
      g_nb_wait_ms = RETRY_MIN_MS;
      g_nb_tries = 0;
    }
    if (now - g_nb_at >= g_nb_wait_ms) {
      // The core keeps reconnecting by itself after "AP not found" and most
      // other reasons, so in the usual case this changes nothing; it is for
      // the reasons the core gives up on. Skipped while associated and
      // waiting for a lease - start() would drop that association.
      if (!net_wifi::associated()) {
        net_wifi::Config w;
        w.ssid = cfg.wifi_ssid;
        w.password = cfg.wifi_pass;
        net_wifi::start(w);
        ++g_nb_tries;
        Serial.printf("  WiFi still down - connect restarted (%u)\n", static_cast<unsigned>(g_nb_tries));
      }
      g_nb_at = now;
      g_nb_wait_ms = nextBackoff(g_nb_wait_ms);
    }
    snprintf(note, sizeof(note), "retrying, next restart in %lu s",
             static_cast<unsigned long>((g_nb_wait_ms - (now - g_nb_at) + 999) / 1000));
    netNote(note);
    return;
  }
  if (g_nb == NetBoot::Wifi) {
    Serial.printf("  WiFi up after %lu s\n", static_cast<unsigned long>(now / 1000));
    boot::stage(boot::Stage::Wifi, boot::State::Ok, net_wifi::ipAddress());
    boot::stage(boot::Stage::Time, boot::State::Running, "SNTP");
    time_sync::startSntp();
    g_nb = NetBoot::Sntp;
    g_nb_at = now;
    g_nb_wait_ms = RETRY_MIN_MS;
    g_nb_tries = 0;
  }
  if (!time_sync::pollSntp()) {
    if (now - g_nb_at >= g_nb_wait_ms) {
      time_sync::startSntp();  // stops the running client first; never two
      ++g_nb_tries;
      g_nb_at = now;
      g_nb_wait_ms = nextBackoff(g_nb_wait_ms);
      Serial.printf("  SNTP still silent - client restarted (%u)\n", static_cast<unsigned>(g_nb_tries));
    }
    snprintf(note, sizeof(note), "no time yet, SNTP restart in %lu s",
             static_cast<unsigned long>((g_nb_wait_ms - (now - g_nb_at) + 999) / 1000));
    netNote(note);
    return;
  }
  Serial.printf("  network up after %lu s - starting the feeds\n", static_cast<unsigned long>(now / 1000));
  startNetStack();
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m27 UI ===");
  heapLine("boot");
  if (!i2c_bus::begin() || !ch422g::begin() || !rtc::begin()) {
    // Not on the glass: backlight, panel reset and touch reset all hang on
    // this bus.
    stop("bus/expander/RTC bring-up failed");
    return;
  }
  const uint32_t asked = g_after_restart;
  const bool wanted = asked == RESTORE_MAGIC || asked == SETUP_MAGIC;
  Serial.printf("  reset reason %d%s\n", static_cast<int>(esp_reset_reason()), wanted ? ", setup or restore asked for" : "");
  // Before anything has NVS open. An erase that fails leaves the settings or
  // damages them; load() below finds out, and the glass says so.
  bool erase_failed = false;
  if (asked == ERASE_MAGIC && g_erase_check == ~ERASE_MAGIC) {
    g_after_restart = 0;
    g_erase_check = 0;
    erase_failed = !settings_store::eraseEverything();
    Serial.printf("  erase everything: %s\n", erase_failed ? settings_store::lastError() : "done");
  }
  settings_store::Load loaded;
  {
    config_store::Values v;
    loaded = settings_store::load(&v);
    if (loaded == settings_store::Load::Ok) {
      config_store::use(v);
    }
    settings_store::wipe(&v, sizeof(v));
  }
  const bool have = loaded == settings_store::Load::Ok;
  Serial.printf("  settings: %s\n", have ? "loaded from flash"
                                   : loaded == settings_store::Load::Empty ? "none stored" : settings_store::lastError());

  display::Config dcfg;
  dcfg.num_fbs = 2;  // double buffering: see lvgl_port::Config::direct_double
  if (!display::begin(dcfg) || !touch::begin()) {
    stop("display or touch failed");
    return;
  }
  lvgl_port::Config lcfg;
  lcfg.direct_double = true;
  if (!lvgl_port::begin(lcfg)) {
    stop("LVGL failed");
    return;
  }
  g_lvgl = true;
  if (!have || wanted) {
    configure(loaded, asked);
    g_after_restart = 0;
  }
  const config_store::Values &cfg = config_store::values();
  config_store::report();
  time_sync::setZone(cfg.timezone);  // display only; everything else stays UTC
  if (!ui::begin(cfg.fiat, false)) {
    stop("UI failed");
    return;
  }
  g_ui = true;
  ui_settings::setDevice({requestSetup, requestRestore, requestErase});
  if (erase_failed) {
    kit::problem("Not erased", "The settings are still on this display. Try again, or erase it over USB.");
  }
  boot::begin(BUILD_REV);
  boot::stage(boot::Stage::Settings, boot::State::Ok, "loaded");
  boot::stage(boot::Stage::Display, boot::State::Ok, nullptr);
  // The RTC seed does not need the network, so it comes before it: with
  // the coin cell fitted the clock is right from the first second, and a
  // boot without WiFi still shows the time. What it reports is the first
  // thing to read after a power cut - that is the cell's whole job.
  {
    char line[64];
    if (time_sync::seedFromRtc() == time_sync::Source::RTC) {
      const time_t now = time(nullptr);
      struct tm t;
      gmtime_r(&now, &t);
      snprintf(line, sizeof(line), "RTC %04d-%02d-%02d %02d:%02d:%02d UTC", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday,
               t.tm_hour, t.tm_min, t.tm_sec);
    } else {
      snprintf(line, sizeof(line), "RTC not used: %s", time_sync::lastError());
    }
    Serial.printf("  time seed: %s\n", line);
    boot::stage(boot::Stage::Time, boot::State::Running, line);
  }
  net_wifi::setWaitHook(bootPump);
  time_sync::setWaitHook(bootPump);
  g_boot_deadline = millis() + 30000;
  alarms::begin(cfg);  // m28
  ui::syncSymbols();
  Serial.printf("  alarms loaded: %u\n", static_cast<unsigned>(alarms::count()));
  ui::refresh();
  lvgl_port::handler();
  display::setBacklight(true);
  heapLine("display+lvgl+ui");

#ifdef M27_NO_NET
  // Isolation build: everything except the network. If the panel stays
  // clean for minutes here and not with the network up, the trigger is
  // network activity on core 0, not the display path.
  Serial.println("  M27_NO_NET: network left off on purpose");
  boot::stage(boot::Stage::Wifi, boot::State::Skipped, "isolation build");
  g_boot_deadline = millis() + 3000;
  return;
#endif
  if (!config_store::haveWifi()) {
    // A restore refuses a file without WiFi, so this is not expected. Final:
    // waiting does not change the settings.
    bootFail(boot::Stage::Wifi, "no WiFi credentials - showing the empty UI");
    netNote("not configured");
    return;
  }
  boot::stage(boot::Stage::Wifi, boot::State::Running, cfg.wifi_ssid);
  net_wifi::Config w;
  w.ssid = cfg.wifi_ssid;
  w.password = cfg.wifi_pass;
  if (!net_wifi::begin(w)) {
    bootRetry(boot::Stage::Wifi, net_wifi::lastError(), NetBoot::Wifi);
    return;
  }
  boot::stage(boot::Stage::Wifi, boot::State::Ok, net_wifi::ipAddress());
  boot::stage(boot::Stage::Time, boot::State::Running, "SNTP");
  if (!time_sync::syncSntp(15000)) {
    // The SNTP client is still running; netRetryStep() polls for its late
    // answer before it restarts anything.
    bootRetry(boot::Stage::Time, time_sync::lastError(), NetBoot::Sntp);
    return;
  }
  startNetStack();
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

// Night mode: display off inside the window of local hours, any touch wakes
// it for 30 s, and a fired alarm until it is confirmed (if chosen). The
// board's backlight is on/off only (EXIO2, which also drives the panel's
// DISP), so "dim" is not on offer. LVGL keeps rendering meanwhile; what it
// drew is on the glass the moment DISP returns.
bool g_dark = false;
void nightMode() {
  static uint32_t woke_at = 0;
  const config_store::Values &cfg = config_store::values();
  bool in_window = false;
  if (cfg.night_from >= 0 && cfg.night_to >= 0 && time_sync::timeKnown()) {
    const time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    const int h = t.tm_hour;
    in_window = cfg.night_from <= cfg.night_to ? (h >= cfg.night_from && h < cfg.night_to)
                                               : (h >= cfg.night_from || h < cfg.night_to);  // wraps midnight
  }
  uint32_t reads, pressed;
  int32_t tx, ty;
  lvgl_port::touchStats(&reads, &pressed, &tx, &ty, false);
  static uint32_t last_pressed = 0;
  if (pressed != last_pressed) {
    // The 10 s report sets the counter back to 0; that is no touch.
    if (pressed != 0) {
      woke_at = millis();
    }
    last_pressed = pressed;
  }
  const bool alarm = cfg.alarm_wake != 0 && alarms::firedCount() > 0;
  const bool want_dark = in_window && !alarm && (millis() - woke_at > 30000);
  if (want_dark != g_dark) {
    g_dark = want_dark;
    display::setBacklight(!g_dark);
    kit::shield(g_dark);
    Serial.printf("  night: display %s%s\n", g_dark ? "off" : "on", alarm ? ", for an alarm" : "");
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
  if (!g_ui) {
    // Stopped in run(). Only the screen that says why is kept alive.
    if (g_lvgl) {
      lvgl_port::handler();
    }
    if (millis() - last_report >= 10000) {
      last_report = millis();
      Serial.printf("  [state] STOPPED - %s\n", g_stop);
    }
    delay(5);
    return;
  }
  static bool pub_was_up = false, priv_was_up = false;

  // Boot screen: the stages the net task completes on its own, then the fade.
  if (boot::active()) {
    static bool hist_done = false, mkt_done = false, acct_done = false;
    if (!hist_done && g_net && !history::loading() && (history::count() > 0 || history::lastError()[0] != '\0')) {
      hist_done = true;
      char d[48];
      snprintf(d, sizeof(d), "%u candles", static_cast<unsigned>(history::count()));
      boot::stage(boot::Stage::History, history::count() > 0 ? boot::State::Ok : boot::State::Failed,
                  history::count() > 0 ? d : history::lastError());
      boot::stage(boot::Stage::Market, boot::State::Running, "ws.kraken.com");
    }
    if (!mkt_done && market::connected()) {
      mkt_done = true;
      boot::stage(boot::Stage::Market, boot::State::Ok, "ticker subscribed");
      if (config_store::haveApiCredentials()) {
        boot::stage(boot::Stage::Account, boot::State::Running, "ws-auth.kraken.com");
      }
    }
    if (!acct_done && account::connected()) {
      acct_done = true;
      boot::stage(boot::Stage::Account, boot::State::Ok, "balances subscribed");
    }
    const bool complete = g_net && mkt_done && (acct_done || !config_store::haveApiCredentials());
    if (complete || millis() > g_boot_deadline) {
      net_wifi::setWaitHook(nullptr);
      time_sync::setWaitHook(nullptr);
      ui::refresh();
      boot::finish(ui::screen());
    }
  }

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
  if (g_dark) {
    nightMode();  // a touch in the dark is answered now, not within a second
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
    // Valuation pairs follow the account. Until 2026-12-28 they were added
    // once, after the first snapshot, so an asset bought later - or first
    // seen in the snapshot after a reconnect - stayed unpriced until a
    // reset. The unlocked read is one word and only decides whether to look
    // properly; a stale value costs one pass.
    if (account::assetsVersion() != g_valued_version) {
      size_t held, dropped;
      {
        net_task::Lock lock;
        g_valued_version = account::assetsVersion();
        held = account::count();
        dropped = account::dropped();
      }
      // The market table holds 16 pairs. One that does not fit leaves its
      // asset unpriced; the Portfolio total counts it as "not in total", and
      // this line says why.
      const size_t refused = ui::syncSymbols();
      Serial.printf("  assets changed: %u held (%u more than the table holds), %u pair(s) refused (market table full)\n",
                    static_cast<unsigned>(held), static_cast<unsigned>(dropped), static_cast<unsigned>(refused));
    }
  }
  if (millis() - last_refresh >= 1000) {
    last_refresh = millis();
    alarms::evaluate();  // m28: drives DO0/DO1 from this task only
    netRetryStep();      // before the refresh, so the status line is current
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
    {
      uint32_t st, rs, rm;
      lvgl_port::refreshProbe(&st, &rs, &rm, true);
      Serial.printf("  clock probe: time() %lu, millis %lu, ui::refresh calls %u, status shows '%s'\n",
                    static_cast<unsigned long>(time(nullptr)), static_cast<unsigned long>(millis()),
                    static_cast<unsigned>(ui::refreshCalls()), ui::lastClockText());
      Serial.printf("  refr probe: REFR_START %u, RENDER_START %u, REFR_READY %u, max 'next timer in' %u ms\n",
                    static_cast<unsigned>(st), static_cast<unsigned>(rs),
                    static_cast<unsigned>(lvgl_port::refreshCycles()), static_cast<unsigned>(rm));
    }
    Serial.printf("  lvgl handler: %u passes, max %u ms, avg %.1f ms | frames presented %u, "
                  "cycles %u, by-event %u, vsync timeouts %u, panel vsync %u, wraps %u, writeback fails %u | "
                  "max vsync gap %.1f ms, nvs writes %u\n",
                  static_cast<unsigned>(passes), static_cast<unsigned>(pass_max_ms),
                  passes ? static_cast<double>(pass_sum_ms) / passes : 0.0,
                  static_cast<unsigned>(lvgl_port::presentCount()),
                  static_cast<unsigned>(lvgl_port::refreshCycles()),
                  static_cast<unsigned>(lvgl_port::presentsByEvent()),
                  static_cast<unsigned>(lvgl_port::presentTimeouts()),
                  static_cast<unsigned>(display::vsyncCount()),
                  static_cast<unsigned>(display::frameBufCompleteCount()),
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
    if (g_nb_note[0] != '\0') {
      Serial.printf("  [net] wifi %s, %s\n", net_wifi::connected() ? "up" : "DOWN", g_nb_note);
    }
    Serial.printf("  [state] %s\n", !g_ok ? "FAIL"
                                    : (g_nb == NetBoot::Wifi || g_nb == NetBoot::Sntp) ? "ok, network not up yet" : "ok");
  }
  delay(2);
}
