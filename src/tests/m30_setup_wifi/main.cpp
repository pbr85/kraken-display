// m30 — the setup WiFi beside the running panel.
//
// The riskiest part of "Setup without the card" (SPEC) on its own: an access
// point, a name server and a web page on core 0 while core 1 draws QR codes.
// Questions it answers:
//
//  1. Does the picture stay steady? Only a person at the glass can say; the
//     counters below are the supporting evidence. The countdown ticks once a
//     second and is the thing to watch.
//  2. What does it cost in internal RAM, and does all of it come back? Close
//     and open it a few times: "closed" must return to the same figure.
//  3. How do iOS and Android treat the page? The page/redirect counters tell
//     whether the phone opened it by itself.
//  4. Does the phone get its answer before the radio changes channel for the
//     WiFi test?
//
// Nothing is stored, and the card is not needed. The setup password is a
// secret and is on the glass only.

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <lvgl.h>

#include "app/setup_portal.h"
#include "app/setup_screen.h"
#include "build_info.h"
#include "drivers/display_rgb.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/lvgl_port.h"
#include "drivers/touch_gt911.h"

namespace {

const char *g_fail = nullptr;
uint32_t g_opened = 0;           // sessions seen
uint32_t g_closed_first = 0;     // internal RAM free after the first session closed
uint32_t g_closed_last = 0;      // ... and after the latest

const char *name(setup_portal::State s) {
  using setup_portal::State;
  switch (s) {
    case State::Off: return "off";
    case State::Starting: return "starting";
    case State::Waiting: return "waiting";
    case State::Joined: return "joined";
    case State::Testing: return "testing";
    case State::WifiFailed: return "wifi failed";
    case State::KeyFailed: return "key failed";
    case State::Done: return "done";
    case State::TimedOut: return "timed out";
  }
  return "?";
}

void heapLine(const char *stage) {
  Serial.printf("  heap %-14s internal %7u free, largest %7u, low-water %7u\n", stage,
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
}

const char *run() {
  if (!i2c_bus::begin() || !ch422g::begin()) {
    return "bus or expander";
  }
  display::Config dcfg;
  dcfg.num_fbs = 2;
  if (!display::begin(dcfg) || !touch::begin()) {
    return "display or touch";
  }
  lvgl_port::Config lcfg;
  lcfg.direct_double = true;
  if (!lvgl_port::begin(lcfg)) {
    return "LVGL";
  }
  heapLine("display+lvgl");
  setup_portal::begin();
  setup_screen::begin();
  lvgl_port::handler();
  display::setBacklight(true);
  return nullptr;
}

}  // namespace

void setup() {
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  esp_log_level_set("*", ESP_LOG_NONE);
  Serial.printf("\n=== waveshare_touch43b - m30 setup WiFi (%s) ===\n", BUILD_REV);
  g_fail = run();
}

void loop() {
  static uint32_t last_ui = 0, last_report = 0, pass_max = 0;
  static bool was_running = false;
  if (g_fail == nullptr) {
    const uint32_t t0 = millis();
    lvgl_port::handler();
    const uint32_t dt = millis() - t0;
    pass_max = dt > pass_max ? dt : pass_max;
    if (millis() - last_ui >= 250) {
      last_ui = millis();
      setup_screen::refresh();
    }
    const bool now_running = setup_portal::running();
    if (now_running && !was_running) {
      ++g_opened;
    } else if (!now_running && was_running) {
      // The idle task still has to free the ended task's stack.
      delay(50);
      g_closed_last = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
      if (g_closed_first == 0) {
        g_closed_first = g_closed_last;
      }
    }
    was_running = now_running;
  }
  if (millis() - last_report >= 10000) {
    last_report = millis();
    if (g_fail != nullptr) {
      Serial.printf("  [state] FAIL: %s\n", g_fail);
    } else {
      const setup_portal::Status s = setup_portal::status();
      Serial.printf("  [%4lus] portal %s%s%s  session %u  phones %u  scan %u  pages %u  redirects %u  refused %u  key %s\n",
                    static_cast<unsigned long>(millis() / 1000), name(s.state), setup_portal::lastError()[0] ? ": " : "",
                    setup_portal::lastError(), static_cast<unsigned>(g_opened), s.phones, s.networks,
                    static_cast<unsigned>(s.pages), static_cast<unsigned>(s.redirects),
                    static_cast<unsigned>(s.rejected), s.key_entered ? "set" : "missing");
      heapLine(name(s.state));
      Serial.printf("  closed: internal free %u after the first session, %u after the latest\n",
                    static_cast<unsigned>(g_closed_first), static_cast<unsigned>(g_closed_last));
      Serial.printf("  panel: vsync %u, gap max %.1f ms, present timeouts %u, writeback fails %u | lvgl pass max %u ms\n",
                    static_cast<unsigned>(display::vsyncCount()), display::vsyncGapMaxUs(true) / 1000.0,
                    static_cast<unsigned>(lvgl_port::presentTimeouts()),
                    static_cast<unsigned>(lvgl_port::writebackFailures()), static_cast<unsigned>(pass_max));
      pass_max = 0;
    }
  }
  delay(5);
}
