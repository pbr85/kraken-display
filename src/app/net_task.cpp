#include "net_task.h"

#include <Arduino.h>
#include <esp_timer.h>

#include "account.h"
#include "history.h"
#include "market.h"
#include "pairs.h"

namespace net_task {
namespace {

SemaphoreHandle_t g_mutex = nullptr;
const char *g_key = nullptr;
const char *g_secret = nullptr;
bool g_account = false;
char g_chart[16] = "";
uint16_t g_chart_interval = 60;
char g_chart_req[16] = "";
volatile bool g_chart_pending = false;
ChartLoad g_chart_load = ChartLoad::Idle;  // of g_chart_req; both under the lock
volatile uint32_t g_max_wait_us = 0;
volatile uint32_t g_max_hold_us = 0;

// A finished load reports its outcome, unless a newer request is waiting:
// then the state already belongs to that one.
void settleChart(bool ok) {
  Lock lock;
  if (!g_chart_pending) {
    g_chart_load = ok ? ChartLoad::Idle : ChartLoad::Failed;
  }
}

void task(void *) {
  // Bring-up happens here, not on the caller: the token call is a full TLS
  // round trip, and it belongs on the core that will own the sockets.
  // History first: one TLS session, gone before the two sockets exist.
  if (g_chart[0] != '\0') {
    {
      Lock lock;
      if (!g_chart_pending) {  // a tap may have come before this task
        strncpy(g_chart_req, g_chart, sizeof(g_chart_req) - 1);
        g_chart_load = ChartLoad::Loading;
      }
    }
    const bool ok = history::fetch(g_chart, g_chart_interval);
    settleChart(ok);
    if (ok) {
      Serial.printf("  history: %u candles of %s at %u min\n",
                    static_cast<unsigned>(history::count()), g_chart,
                    static_cast<unsigned>(g_chart_interval));
    } else {
      Serial.printf("  history: FAILED — %s\n", history::lastError());
    }
    market::setChartSymbol(g_chart, g_chart_interval);
  }
  market::begin();
  if (g_account) {
    account::begin(g_key, g_secret);
  }
  for (;;) {
    if (g_chart_pending) {
      char sym[16];
      {
        Lock lock;
        strncpy(sym, g_chart_req, sizeof(sym) - 1);
        sym[sizeof(sym) - 1] = '\0';
        g_chart_pending = false;
      }
      const uint16_t iv = g_chart_interval;  // the UI task may change it meanwhile
      if (strcmp(sym, history::symbol()) == 0 && iv == history::intervalMin()) {
        settleChart(true);
      } else {
        const bool ok = history::fetch(sym, iv);
        settleChart(ok);
        if (ok) {
          market::setChartSymbol(sym, iv);
          Serial.printf("  history: %u candles of %s (requested from the UI)\n",
                        static_cast<unsigned>(history::count()), sym);
        } else {
          Serial.printf("  history: %s FAILED — %s\n", sym, history::lastError());
        }
      }
    }
    pairs::loop();
    market::loop();
    if (g_account) {
      account::loop();
    }
    // The socket reads above block when idle, so no further pacing is
    // needed; this yield only matters when both sockets are busy.
    vTaskDelay(1);
  }
}

}  // namespace

bool begin(const char *api_key, const char *secret_b64, bool have_account) {
  if (g_mutex == nullptr) {
    g_mutex = xSemaphoreCreateRecursiveMutex();
    if (g_mutex == nullptr) {
      return false;
    }
  }
  g_key = api_key;
  g_secret = secret_b64;
  g_account = have_account;
  // 10 KB: two TLS clients' worth of call depth plus cJSON. The Arduino
  // loop task managed the same work in 8 KB; the margin is deliberate.
  return xTaskCreatePinnedToCore(task, "net", 10240, nullptr, 1, nullptr, 0) ==
         pdPASS;
}

void setChart(const char *symbol, uint16_t interval_min) {
  strncpy(g_chart, symbol, sizeof(g_chart) - 1);
  g_chart_interval = interval_min;
}

void requestChart(const char *symbol) {
  Lock lock;
  if (g_chart_load != ChartLoad::Loading && strcmp(symbol, history::symbol()) == 0 &&
      g_chart_interval == history::intervalMin()) {
    g_chart_load = ChartLoad::Idle;  // already on the chart; also clears a failed other pair
    return;
  }
  strncpy(g_chart_req, symbol, sizeof(g_chart_req) - 1);
  g_chart_req[sizeof(g_chart_req) - 1] = '\0';
  g_chart_pending = true;
  g_chart_load = ChartLoad::Loading;
}

void setChartInterval(uint16_t interval_min) {
  Lock lock;
  g_chart_interval = interval_min;
  if (g_chart_req[0] != '\0') {
    g_chart_pending = true;
    g_chart_load = ChartLoad::Loading;
  }
}

ChartLoad chartLoad(char *symbol, size_t cap) {
  Lock lock;
  snprintf(symbol, cap, "%s", g_chart_req);
  return g_chart_load;
}

Lock::Lock() : taken_us_(0) {
  if (g_mutex != nullptr) {
    const int64_t t0 = esp_timer_get_time();
    xSemaphoreTakeRecursive(g_mutex, portMAX_DELAY);
    const uint32_t waited = static_cast<uint32_t>(esp_timer_get_time() - t0);
    if (waited > g_max_wait_us) {
      g_max_wait_us = waited;
    }
    taken_us_ = static_cast<uint32_t>(esp_timer_get_time());
  }
}
Lock::~Lock() {
  if (g_mutex != nullptr) {
    const uint32_t held = static_cast<uint32_t>(esp_timer_get_time()) - taken_us_;
    if (held > g_max_hold_us) {
      g_max_hold_us = held;
    }
    xSemaphoreGiveRecursive(g_mutex);
  }
}

void lockStats(uint32_t *max_wait_us, uint32_t *max_hold_us, bool reset) {
  *max_wait_us = g_max_wait_us;
  *max_hold_us = g_max_hold_us;
  if (reset) {
    g_max_wait_us = 0;
    g_max_hold_us = 0;
  }
}

}  // namespace net_task
