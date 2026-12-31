#include "net_wifi.h"

#include <Arduino.h>
#include <WiFi.h>
#include <stdio.h>

namespace net_wifi {
namespace {

char g_ip[16] = "0.0.0.0";
const char *g_err = "";

void formatIp() {
  const IPAddress ip = WiFi.localIP();
  // Built by hand rather than via IPAddress::toString(), which returns an
  // Arduino String. Not worth a heap allocation for four numbers.
  snprintf(g_ip, sizeof(g_ip), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

}  // namespace

void (*g_wait)() = nullptr;

void setWaitHook(void (*fn)()) { g_wait = fn; }

bool start(const Config &cfg) {
  if (cfg.ssid == nullptr || cfg.ssid[0] == '\0') {
    g_err = "no wifi_ssid in /kraken.conf";
    return false;
  }

  // Don't let the core rewrite the credentials into NVS on every boot: we
  // already hold them, and the flash wear buys nothing.
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.begin(cfg.ssid, cfg.password);
  return true;
}

bool begin(const Config &cfg) {
  if (!start(cfg)) {
    return false;
  }

  const uint32_t deadline = millis() + cfg.connect_timeout_ms;
  while (WiFi.status() != WL_CONNECTED && millis() < deadline) {
    if (g_wait != nullptr) {
      g_wait();
    } else {
      delay(50);
    }
  }
  if (WiFi.status() != WL_CONNECTED) {
    g_err = "association or DHCP timed out";
    return false;
  }
  formatIp();
  g_err = "";
  return true;
}

bool connected() { return WiFi.status() == WL_CONNECTED; }

bool associated() {
  const wl_status_t s = WiFi.status();
  return s == WL_CONNECTED || s == WL_IDLE_STATUS;
}

const char *ipAddress() {
  if (connected()) {
    formatIp();
  }
  return g_ip;
}

int rssiDbm() { return connected() ? WiFi.RSSI() : 0; }

const char *lastError() { return g_err; }

void end() {
  WiFi.disconnect(true, false);
  WiFi.mode(WIFI_OFF);
  snprintf(g_ip, sizeof(g_ip), "0.0.0.0");
}

}  // namespace net_wifi
