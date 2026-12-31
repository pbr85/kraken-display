// The network runs on its own core, and this is why.
//
// WiFiClientSecure::available() calls mbedtls_ssl_read(ctx, NULL, 0), which
// fetches the next TLS record through a blocking recv() bounded by the
// socket's receive timeout. On an idle socket that is up to a second per
// call (Kraken's heartbeat cadence), and with two sockets polled from the
// Arduino loop the UI was being starved for seconds at a time — touch felt
// like it was sampled every few seconds. It was: LVGL ran only between the
// two blocking reads.
//
// So both sockets live in one FreeRTOS task pinned to core 0, next to the
// WiFi stack, and the Arduino loop (core 1) keeps LVGL, touch and the
// 1 Hz screen refresh. The two sides share the market and account tables
// under one recursive mutex; writers hold it for a few dozen bytes at a
// time, and ui::refresh() copies under it and formats outside it.
//
// All socket I/O — including subscribe messages — happens on this task.
// The UI never touches a socket; it queues a symbol and this task sends.

#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace net_task {

// Starts the task. have_account selects whether the private socket (and
// its token call) is brought up. Credentials must outlive the run.
bool begin(const char *api_key, const char *secret_b64, bool have_account);

// Optional, before begin(): load chart history for this symbol over REST on
// the net task, before either socket exists, then follow it live.
void setChart(const char *symbol, uint16_t interval_min);

// From the UI task: chart this symbol next. The net task fetches its history
// (one TLS session, blocking there for a few seconds — the sockets wait) and
// moves the ohlc subscription. Idempotent for the current symbol.
void requestChart(const char *symbol);

// From the UI task: other candles for the pair on the chart.
void setChartInterval(uint16_t interval_min);

// Where the last chart request stands, and for which pair. Loading from the
// moment of the request, not from the first byte: connecting is most of the
// wait. A failed load is not repeated; requestChart() again tries again.
enum class ChartLoad : uint8_t { Idle, Loading, Failed };
ChartLoad chartLoad(char *symbol, size_t cap);

// RAII guard for the shared tables. Recursive, so a holder may call
// accessors that also take it.
class Lock {
 public:
  Lock();
  ~Lock();
 private:
  uint32_t taken_us_;
};

// Diagnostics for a suspected stall: the longest wait to take the lock and
// the longest hold, in microseconds, since the last reset of the figures.
// A UI that freezes for tens of seconds while the log keeps running is
// either waiting here or inside the touch read; this tells which.
void lockStats(uint32_t *max_wait_us, uint32_t *max_hold_us, bool reset);

}  // namespace net_task
