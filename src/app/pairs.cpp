#include "pairs.h"

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <string.h>

extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace pairs {
namespace {

constexpr size_t CAP = 3000;  // 1441 listed on 2026-12-31

char (*g_names)[NAME_LEN] = nullptr;
size_t g_count = 0;  // written before g_state says Ready, not touched after
std::atomic<State> g_state{State::Idle};
const char *g_err = "";

// The WebSocket feed says BTC and DOGE where this list still says XBT, XDG.
bool modern(const char *in, char *out, size_t cap) {
  const char *slash = strchr(in, '/');
  if (slash == nullptr) {
    return false;
  }
  char part[2][16];
  const size_t n = static_cast<size_t>(slash - in);
  if (n >= sizeof(part[0]) || strlen(slash + 1) >= sizeof(part[1])) {
    return false;
  }
  memcpy(part[0], in, n);
  part[0][n] = '\0';
  strcpy(part[1], slash + 1);
  for (auto &p : part) {
    if (strcmp(p, "XBT") == 0) {
      strcpy(p, "BTC");
    } else if (strcmp(p, "XDG") == 0) {
      strcpy(p, "DOGE");
    }
  }
  return static_cast<size_t>(snprintf(out, cap, "%s/%s", part[0], part[1])) < cap;
}

bool fetch() {
  if (g_names == nullptr) {
    g_names = static_cast<char(*)[NAME_LEN]>(heap_caps_malloc(CAP * NAME_LEN, MALLOC_CAP_SPIRAM));
  }
  uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(2048, MALLOC_CAP_SPIRAM));
  if (g_names == nullptr || buf == nullptr) {
    heap_caps_free(buf);
    g_err = "no memory for the list";
    return false;
  }
  WiFiClientSecure tls;
  tls.setCACertBundle(x509_bundle_start, static_cast<size_t>(x509_bundle_end - x509_bundle_start));
  tls.setHandshakeTimeout(20);
  if (tls.connect("api.kraken.com", 443) != 1) {
    heap_caps_free(buf);
    g_err = "no connection to Kraken";
    return false;
  }
  // HTTP/1.0: no chunk sizes in the middle of a name.
  tls.print("GET /0/public/AssetPairs HTTP/1.0\r\nHost: api.kraken.com\r\nUser-Agent: waveshare-touch43b\r\n"
            "Accept: application/json\r\nConnection: close\r\n\r\n");
  Parser p = {};
  p.names = g_names;
  p.cap = CAP;
  bool done = false, body = false;
  int blank = 0;
  uint32_t last = millis();
  const uint32_t t0 = last;
  while (!done && millis() - last < 10000 && millis() - t0 < 60000) {
    const int have = tls.available();
    if (have <= 0) {
      if (!tls.connected()) {
        break;
      }
      delay(2);
      continue;
    }
    const int n = tls.read(buf, have < 2048 ? have : 2048);
    if (n <= 0) {
      continue;
    }
    last = millis();
    for (int i = 0; i < n && !done; ++i) {
      const char c = static_cast<char>(buf[i]);
      if (body) {
        done = p.feed(c);
      } else if (c == '\n') {
        body = ++blank == 2;
      } else if (c != '\r') {
        blank = 0;
      }
    }
  }
  tls.stop();
  heap_caps_free(buf);
  if (!done || p.count == 0) {
    g_err = "the list did not arrive complete";
    return false;
  }
  g_count = p.count;
  Serial.printf("  pairs: %u tradable, %lu ms\n", static_cast<unsigned>(g_count), static_cast<unsigned long>(millis() - t0));
  return true;
}

int quoteRank(const char *q, const char *fiat) {
  static const char *const order[] = {"EUR", "USD", "USDT", "USDC", "BTC"};
  if (strcmp(q, fiat) == 0) {
    return 0;
  }
  for (int i = 0; i < 5; ++i) {
    if (strcmp(q, order[i]) == 0) {
      return i + 1;
    }
  }
  return 6;
}

// Smaller is better; -1 is no match.
int score(const char *name, const char *typed, const char *fiat) {
  const char *slash = strchr(name, '/');
  const char *at = strstr(name, typed);
  if (at == nullptr || slash == nullptr) {
    return -1;
  }
  const size_t base = static_cast<size_t>(slash - name);
  const int where = at != name ? 2 : (strlen(typed) >= base ? 0 : 1);
  return where * 1000 + static_cast<int>(where == 0 ? 0 : base) * 10 + quoteRank(slash + 1, fiat);
}

}  // namespace

bool Parser::feed(char c) {
  if (in_string) {
    if (c != '"') {
      if (n + 1 < sizeof(cur)) {
        cur[n++] = c;
      }
      return false;
    }
    in_string = false;
    cur[n] = '\0';
    // Every entry has "wsname":"XBT/EUR" and, later, "status":"online".
    if (strcmp(prev, "wsname") == 0) {
      memcpy(name, cur, sizeof(name));
    } else if (strcmp(prev, "status") == 0) {
      if (strcmp(cur, "online") == 0 && count < cap && modern(name, names[count], NAME_LEN)) {
        ++count;
      }
      name[0] = '\0';
    }
    memcpy(prev, cur, sizeof(prev));
    return false;
  }
  switch (c) {
    case '"': in_string = true; n = 0; break;
    case '{': ++depth; break;
    case '}': return --depth == 0;
    default: break;
  }
  return false;
}

State state() { return g_state; }
const char *lastError() { return g_err; }

void request() {
  if (g_state == State::Idle || g_state == State::Failed) {
    g_state = State::Loading;
  }
}

void loop() {
  if (g_state != State::Loading) {
    return;
  }
  const bool ok = fetch();
  if (!ok) {
    Serial.printf("  pairs: FAILED - %s\n", g_err);
  }
  g_state = ok ? State::Ready : State::Failed;
}

size_t search(const char *typed, const char *fiat, char (*out)[NAME_LEN], size_t max, size_t *total) {
  *total = 0;
  if (g_state != State::Ready || typed[0] == '\0' || max > 8) {
    return 0;
  }
  size_t best[8];
  int value[8];
  size_t n = 0;
  for (size_t i = 0; i < g_count; ++i) {
    const int s = score(g_names[i], typed, fiat);
    if (s < 0) {
      continue;
    }
    ++*total;
    size_t k = n;
    while (k > 0 && (s < value[k - 1] || (s == value[k - 1] && strcmp(g_names[i], g_names[best[k - 1]]) < 0))) {
      --k;
    }
    if (k >= max) {
      continue;
    }
    n = n < max ? n + 1 : max;
    for (size_t j = n - 1; j > k; --j) {
      best[j] = best[j - 1];
      value[j] = value[j - 1];
    }
    best[k] = i;
    value[k] = s;
  }
  for (size_t i = 0; i < n; ++i) {
    memcpy(out[i], g_names[best[i]], NAME_LEN);
  }
  return n;
}

}  // namespace pairs
