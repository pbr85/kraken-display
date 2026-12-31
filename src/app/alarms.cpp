#include "alarms.h"

#include <Arduino.h>
#include <string.h>
#include <time.h>

#include "drivers/time_sync.h"
#include "drivers/settings_store.h"

#include "board_pins.h"
#include "drivers/ioexp_ch422g.h"
#include "market.h"
#include "net_task.h"

namespace alarms {
namespace {

Status g_a[config_store::MAX_ALARMS];
size_t g_n = 0;
bool g_out[2] = {false, false};
HistoryEntry g_hist[HISTORY];
size_t g_hist_n = 0;    // entries stored (<= HISTORY)
size_t g_hist_head = 0; // next write slot
const char *g_err = "";

void record(const Status &a, Event ev) {
  HistoryEntry &e = g_hist[g_hist_head];
  e.epoch = time_sync::timeKnown() ? static_cast<uint32_t>(time(nullptr)) : 0;
  strncpy(e.pair, a.pair, sizeof(e.pair) - 1);
  e.pair[sizeof(e.pair) - 1] = '\0';
  e.level = a.level;
  e.above = a.above;
  e.output = a.output;
  e.price = static_cast<float>(a.last_price);
  e.event = ev;
  g_hist_head = (g_hist_head + 1) % HISTORY;
  if (g_hist_n < HISTORY) {
    ++g_hist_n;
  }
}

bool conditionTrue(const Status &a, double price) {
  return a.above ? price > a.level : price < a.level;
}

void drive() {
  bool want[2] = {false, false};
  for (size_t i = 0; i < g_n; ++i) {
    if (g_a[i].state == State::FIRED && g_a[i].output < 2) {
      want[g_a[i].output] = true;
    }
  }
  for (uint8_t o = 0; o < 2; ++o) {
    if (want[o] != g_out[o]) {
      // m19: asserted output reads HIGH at the looped-back input.
      ch422g::setOcBit(o == 0 ? board::EXOC_DO0 : board::EXOC_DO1, want[o]);
      g_out[o] = want[o];
    }
  }
}

}  // namespace

void begin(const config_store::Values &cfg) {
  g_n = 0;
  for (uint8_t i = 0; i < cfg.alarm_count && g_n < config_store::MAX_ALARMS; ++i) {
    const config_store::Alarm &c = cfg.alarms[i];
    add(c.pair, c.above, c.level, c.output);
  }
  ch422g::setOcBit(board::EXOC_DO0, false);
  ch422g::setOcBit(board::EXOC_DO1, false);
  g_out[0] = g_out[1] = false;
}

namespace {
void fill(Status &a, const char *pair, bool above, float level, uint8_t output) {
  memset(&a, 0, sizeof(a));
  strlcpy(a.pair, pair, sizeof(a.pair));
  a.above = above;
  a.level = level;
  a.output = output < 2 ? output : config_store::NO_OUTPUT;
  a.state = State::ARMED;
  // The pair must be priced; harmless if it already is.
  market::addSymbol(pair);
}
}  // namespace

bool add(const char *pair, bool above, float level, uint8_t output) {
  if (g_n >= config_store::MAX_ALARMS) {
    return false;
  }
  fill(g_a[g_n++], pair, above, level, output);
  return true;
}

bool set(size_t i, const char *pair, bool above, float level, uint8_t output) {
  if (i >= g_n) {
    return false;
  }
  fill(g_a[i], pair, above, level, output);
  drive();
  return true;
}

void evaluate() {
  for (size_t i = 0; i < g_n; ++i) {
    Status &a = g_a[i];
    double price = 0.0;
    {
      net_task::Lock lock;
      const market::Tick *t = market::find(a.pair);
      if (t == nullptr) {
        continue;  // no price yet: nothing to decide
      }
      price = t->last;
    }
    a.last_price = price;
    const bool cond = conditionTrue(a, price);
    switch (a.state) {
      case State::ARMED:
        if (cond) {
          a.state = State::FIRED;
          a.fired_at = time_sync::timeKnown() ? static_cast<uint32_t>(time(nullptr)) : 0;
          record(a, Event::FIRED);
        }
        break;
      case State::FIRED:
        break;  // latched until acknowledged
      case State::ACKED:
        if (!cond) {
          a.state = State::ARMED;
          record(a, Event::REARMED);
        }
        break;
    }
  }
  drive();
}

void acknowledge(size_t i) {
  if (i < g_n && g_a[i].state == State::FIRED) {
    g_a[i].state = State::ACKED;
    record(g_a[i], Event::ACKED);
  }
  drive();
}

void acknowledgeAll() {
  for (size_t i = 0; i < g_n; ++i) {
    acknowledge(i);
  }
}

bool remove(size_t i) {
  if (i >= g_n) {
    return false;
  }
  for (size_t k = i; k + 1 < g_n; ++k) {
    g_a[k] = g_a[k + 1];
  }
  --g_n;
  drive();
  return true;
}

bool save() {
  config_store::Alarm list[config_store::MAX_ALARMS];
  memset(list, 0, sizeof(list));
  for (size_t i = 0; i < g_n; ++i) {
    memcpy(list[i].pair, g_a[i].pair, sizeof(list[i].pair));
    list[i].level = g_a[i].level;
    list[i].above = g_a[i].above;
    list[i].output = g_a[i].output;
  }
  config_store::setAlarms(list, static_cast<uint8_t>(g_n));
  // A build that took its configuration from the card (m27, m29) has no
  // record, and must not turn the card's settings into one in passing.
  if (!settings_store::present()) {
    g_err = "no settings stored on this device";
    return false;
  }
  const bool ok = settings_store::save(config_store::values());
  g_err = ok ? "" : settings_store::lastError();
  return ok;
}

const char *lastError() { return g_err; }

size_t historyCount() { return g_hist_n; }
const HistoryEntry *historyAt(size_t i) {
  if (i >= g_hist_n) {
    return nullptr;
  }
  // newest first: head-1 is the newest
  const size_t idx = (g_hist_head + HISTORY - 1 - i) % HISTORY;
  return &g_hist[idx];
}

size_t count() { return g_n; }
const Status *at(size_t i) { return i < g_n ? &g_a[i] : nullptr; }
size_t firedCount() {
  size_t n = 0;
  for (size_t i = 0; i < g_n; ++i) {
    n += g_a[i].state == State::FIRED;
  }
  return n;
}
bool outputAsserted(uint8_t output) { return g_out[output & 1]; }

}  // namespace alarms
