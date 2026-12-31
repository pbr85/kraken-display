// m21 — WiFi + TLS, and the internal-heap budget.
//
// This milestone is a gate, not a feature. Phase 2 needs TLS to Kraken while
// LVGL is running, and both come out of the same pool: internal RAM. Under
// this toolchain neither can be moved to PSRAM —
// CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC=y is compiled into the prebuilt libraries
// and the WiFi stack is internal by nature. m20 left 175,892 bytes free. If
// what follows does not fit inside that, the product's shape changes, and
// that has to be known before any UI is built on top of it.
//
// What is measured, and why it is measured this way:
//
//  - Every stage reports free internal RAM *and* the largest free block.
//    Total free is the misleading number: a TLS handshake needs contiguous
//    blocks, so fragmentation can fail it while plenty of memory remains.
//  - Three TLS sessions are opened and held open at once, because that is the
//    product's worst case: the public market-data socket, the private account
//    socket, and a REST call to refresh the 15-minute WebSocket token while
//    both are live. Measuring one handshake would flatter the result.
//  - The sockets are then closed and the heap re-read. If memory does not
//    come back, something leaks or fragments, and a dashboard that runs for
//    weeks cannot afford either.
//
// The TLS handshake is the whole point here; no WebSocket upgrade is
// attempted (that is m25/m26). One real HTTPS GET is issued against a public
// Kraken endpoint so the transport is proven end to end rather than just
// negotiated.

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <string.h>

#include "board_pins.h"
#include "drivers/config_store.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/net_wifi.h"
#include "drivers/sdcard.h"

#ifndef M21_NO_UI
#include <lvgl.h>

#include "drivers/display_rgb.h"
#include "drivers/lvgl_port.h"
#include "drivers/touch_gt911.h"
#endif

// Height of each LVGL draw buffer, in lines. Overridable so the memory/render
// trade-off can be swept rather than argued about.
#ifndef M21_LVGL_BUF_LINES
#define M21_LVGL_BUF_LINES 10
#endif

// The IDF embeds its CA bundle in libmbedtls.a as a linker-named blob
// (CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y, the full 200-certificate list). Using
// it means no root certificate has to be pinned by hand and none expires out
// from under us. It lives in flash, so it costs no RAM until a chain is
// verified.
extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace {

bool g_ok = true;

struct Heap {
  uint32_t internal_free;
  uint32_t internal_largest;
  uint32_t psram_free;
};

Heap g_prev;
bool g_have_prev = false;

Heap heapNow() {
  Heap h;
  h.internal_free =
      static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  h.internal_largest = static_cast<uint32_t>(
      heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  h.psram_free =
      static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
  return h;
}

#ifndef M21_NO_UI
lv_obj_t *g_log_label = nullptr;
char g_log[1400];

void uiLog(const char *line) {
  if (g_log_label == nullptr) {
    return;
  }
  const size_t used = strlen(g_log);
  snprintf(g_log + used, sizeof(g_log) - used, "%s\n", line);
  lv_label_set_text(g_log_label, g_log);
  lvgl_port::handler();
}
#else
void uiLog(const char *) {}
#endif

// Prints one stage and what it cost since the previous one. The cost is
// stated as a positive "consumed" figure, because a signed delta on a free
// counter reads backwards and invites misreading.
void stage(const char *name) {
  const Heap h = heapNow();
  char line[160];
  if (g_have_prev) {
    const int32_t consumed =
        static_cast<int32_t>(g_prev.internal_free) -
        static_cast<int32_t>(h.internal_free);
    snprintf(line, sizeof(line), "%-26s int %7u  blk %7u  %+7d", name,
             static_cast<unsigned>(h.internal_free),
             static_cast<unsigned>(h.internal_largest),
             static_cast<int>(-consumed));
    Serial.printf("  %-26s internal %7u free, largest %7u, %s %6d\n", name,
                  static_cast<unsigned>(h.internal_free),
                  static_cast<unsigned>(h.internal_largest),
                  consumed >= 0 ? "consumed" : "released",
                  static_cast<int>(consumed >= 0 ? consumed : -consumed));
  } else {
    snprintf(line, sizeof(line), "%-26s int %7u  blk %7u", name,
             static_cast<unsigned>(h.internal_free),
             static_cast<unsigned>(h.internal_largest));
    Serial.printf("  %-26s internal %7u free, largest %7u\n", name,
                  static_cast<unsigned>(h.internal_free),
                  static_cast<unsigned>(h.internal_largest));
  }
  uiLog(line);
  g_prev = h;
  g_have_prev = true;
}

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
  uiLog("FAIL — see serial");
}

// Three sessions held open simultaneously; see the header comment.
WiFiClientSecure g_tls[3];
const char *const TLS_HOST[3] = {"api.kraken.com", "ws.kraken.com",
                                 "ws-auth.kraken.com"};

bool openTls(int i) {
  g_tls[i].setCACertBundle(
      x509_bundle_start,
      static_cast<size_t>(x509_bundle_end - x509_bundle_start));
  g_tls[i].setHandshakeTimeout(20);
  if (g_tls[i].connect(TLS_HOST[i], 443) != 1) {
    char err[128] = {0};
    g_tls[i].lastError(err, sizeof(err));
    Serial.printf("  TLS to %s failed: %s\n", TLS_HOST[i],
                  err[0] != '\0' ? err : "no detail from mbedTLS");
    return false;
  }
  return true;
}

// A real request over session 0, so the transport is proven and not merely
// negotiated. /0/public/Time needs no credentials and no signature.
//
// The reply is scanned as it streams rather than collected into one buffer.
// The first attempt used a 256-byte buffer and never found the payload: the
// response headers alone are longer than that, so the buffer was full before
// the body arrived and the run reported "transport unproven" against a
// perfectly good HTTP 200.
void httpsGetServerTime() {
  g_tls[0].printf(
      "GET /0/public/Time HTTP/1.1\r\nHost: api.kraken.com\r\nUser-Agent: "
      "waveshare-touch43b/m21\r\nConnection: close\r\nAccept: "
      "application/json\r\n\r\n");

  static const char NEEDLE[] = "unixtime";
  const size_t needle_len = sizeof(NEEDLE) - 1;

  char status[64] = {0};
  char found[48] = {0};
  size_t status_n = 0;
  size_t match = 0;
  size_t found_n = 0;
  bool capturing = false;
  bool status_done = false;

  const uint32_t deadline = millis() + 12000;
  while (millis() < deadline && found_n + 1 < sizeof(found)) {
    if (g_tls[0].available() <= 0) {
      if (!g_tls[0].connected()) {
        break;
      }
      delay(10);
      continue;
    }
    const int ci = g_tls[0].read();
    if (ci < 0) {
      continue;
    }
    const char c = static_cast<char>(ci);

    if (!status_done) {
      if (c == '\r' || status_n + 1 >= sizeof(status)) {
        status_done = true;
      } else {
        status[status_n++] = c;
      }
    }

    if (capturing) {
      found[found_n++] = c;
      continue;
    }
    // Rolling match, so no window of the response has to be held in RAM.
    match = (c == NEEDLE[match]) ? match + 1 : (c == NEEDLE[0] ? 1 : 0);
    if (match == needle_len) {
      capturing = true;
    }
  }

  Serial.printf("  HTTP status  : %s\n", status[0] != '\0' ? status : "(none)");
  if (found_n > 0) {
    Serial.printf("  Kraken says  : unixtime%s\n", found);
    uiLog("HTTPS GET ok - Kraken answered");
  } else {
    Serial.println("  no unixtime in the reply - transport unproven");
    uiLog("HTTPS GET: no payload");
  }
}

#ifndef M21_NO_UI
void buildUi() {
  lv_obj_t *scr = lv_screen_active();
  lv_obj_set_style_bg_color(scr, lv_color_hex(0x101828), LV_PART_MAIN);

  lv_obj_t *title = lv_label_create(scr);
  lv_label_set_text(title, "m21 - WiFi + TLS heap budget");
  lv_obj_set_style_text_color(title, lv_color_hex(0xE6EDF3), LV_PART_MAIN);
  lv_obj_set_style_text_font(title, &lv_font_montserrat_24, LV_PART_MAIN);
  lv_obj_align(title, LV_ALIGN_TOP_LEFT, 24, 16);

  g_log_label = lv_label_create(scr);
  lv_obj_set_style_text_color(g_log_label, lv_color_hex(0x9FB3C8),
                              LV_PART_MAIN);
  // Montserrat is proportional, so the columns will not line up perfectly.
  // Readable is enough here; the serial log is the record.
  lv_obj_set_style_text_font(g_log_label, &lv_font_montserrat_14, LV_PART_MAIN);
  lv_label_set_text(g_log_label, "");
  lv_obj_align(g_log_label, LV_ALIGN_TOP_LEFT, 24, 56);
  g_log[0] = '\0';
}
#endif

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m21 WiFi + TLS heap budget ===");
#ifdef M21_NO_UI
  Serial.println("build       : no UI (display and LVGL left out)");
#else
  Serial.println("build       : full UI (display + LVGL running throughout)");
#endif
  Serial.printf("ca bundle   : %u bytes in flash\n",
                static_cast<unsigned>(x509_bundle_end - x509_bundle_start));
  Serial.println();

  stage("boot");

  if (!i2c_bus::begin() || !ch422g::begin()) {
    fail("expander bring-up failed");
    return;
  }

  // Read and released before the display starts: no expander writes while the
  // card is mounted (the SD_CS hazard, see SPEC), and its cost shows up as a
  // stage of its own instead of inside the WiFi figure.
  const bool card = sdcard::begin();
  const bool loaded = card && config_store::load();
  sdcard::end();
  if (!loaded) {
    fail(card ? config_store::lastError() : sdcard::lastError());
    return;
  }
  if (!config_store::haveWifi()) {
    fail("no wifi_ssid in /kraken.conf");
    return;
  }
  Serial.printf("  ssid         : %s\n", config_store::values().wifi_ssid);
  stage("card read");

#ifndef M21_NO_UI
  display::Config dcfg;  // 16 MHz, 10 bounce lines — the m13 optimum
  if (!display::begin(dcfg)) {
    fail("display::begin() failed");
    return;
  }
  if (!touch::begin()) {
    fail("touch::begin() failed");
    return;
  }
  stage("display + touch");

  lvgl_port::Config lcfg;
  // The lever this milestone found. m20 used 40 lines, which is 800*40*2 =
  // 64,000 bytes per buffer and 128,000 for the pair — and the first m21 run
  // measured LVGL taking 129,032 bytes of internal RAM, which is exactly that
  // plus overhead. It left only 87,972 bytes after WiFi, and one TLS session
  // needs ~42,000, so the second one could not allocate.
  //
  // Shrinking the buffers rather than moving them to PSRAM is deliberate:
  // partial-mode rendering is the one thing still running out of fast internal
  // RAM, and m20 measured the software rasteriser — not the flush — as the
  // bottleneck. Trading render speed for memory would attack the wrong end.
  // What this costs in flush count and frame rate is NOT measured here; that
  // belongs to m27, where a real UI can be judged by eye.
  lcfg.buffer_lines = M21_LVGL_BUF_LINES;
  if (!lvgl_port::begin(lcfg)) {
    fail("lvgl_port::begin() failed");
    return;
  }
  buildUi();
  display::setBacklight(true);
  Serial.printf("  draw buffers : 2 x %u bytes (%u lines) in %s\n",
                static_cast<unsigned>(lvgl_port::drawBufferBytes()),
                static_cast<unsigned>(M21_LVGL_BUF_LINES),
                lvgl_port::drawBuffersInPsram() ? "PSRAM" : "internal RAM");
  stage("lvgl");
#endif

  net_wifi::Config wcfg;
  wcfg.ssid = config_store::values().wifi_ssid;
  wcfg.password = config_store::values().wifi_pass;
  if (!net_wifi::begin(wcfg)) {
    fail(net_wifi::lastError());
    return;
  }
  Serial.printf("  ip           : %s   rssi %d dBm\n", net_wifi::ipAddress(),
                net_wifi::rssiDbm());
  stage("wifi associated");

  // Each session is measured on its own so the per-connection cost is a
  // measurement rather than a division.
  for (int i = 0; i < 3; ++i) {
    if (!openTls(i)) {
      char what[64];
      snprintf(what, sizeof(what), "TLS session %d failed", i + 1);
      fail(what);
      // Keep going: how far it got is the useful part of a failure.
      break;
    }
    char label[40];
    snprintf(label, sizeof(label), "tls %d (%s)", i + 1,
             i == 0 ? "api" : (i == 1 ? "ws" : "ws-auth"));
    stage(label);
  }

  if (g_ok) {
    httpsGetServerTime();
    stage("after https GET");
  }

  for (int i = 0; i < 3; ++i) {
    g_tls[i].stop();
  }
  delay(500);
  stage("all sessions closed");

  Serial.println();
  Serial.printf("  low-water internal : %u bytes (lowest ever seen this run)\n",
                static_cast<unsigned>(
                    heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
#ifndef M21_NO_UI
  Serial.printf("  panel vsync count  : %u (the panel kept scanning "
                "throughout)\n",
                static_cast<unsigned>(display::vsyncCount()));
#endif
  if (g_ok) {
    Serial.println("  RESULT: WiFi + three concurrent TLS sessions fit.");
  } else {
    Serial.println("  RESULT: did not fit, or did not connect — see above.");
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
  // Reprint periodically: a result that is consumed on first use is lost to
  // anyone who attaches the monitor a second later. Phase 1 hit that three
  // times, so every milestone since re-reports.
  static uint32_t last = 0;
#ifndef M21_NO_UI
  lvgl_port::handler();
#endif
  if (millis() - last >= 20000) {
    last = millis();
    Serial.printf("  [alive] wifi %s, ip %s, internal %u free, low-water %u\n",
                  net_wifi::connected() ? "up" : "DOWN", net_wifi::ipAddress(),
                  static_cast<unsigned>(
                      heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                  static_cast<unsigned>(
                      heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
  }
  delay(2);
}
