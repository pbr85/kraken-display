#include "ui.h"

#include <Arduino.h>
#include <lvgl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "account.h"
#include "alarms.h"
#include "history.h"
#include "drivers/net_wifi.h"
#include "drivers/time_sync.h"
#include "market.h"
#include "net_task.h"
#include "drivers/config_store.h"
#include "drivers/display_rgb.h"
#include "drivers/lvgl_port.h"
#include "drivers/nonce.h"
#include <esp_heap_caps.h>
#include "build_info.h"
#include "kit.h"
#include "ui_alarms.h"
#include "ui_settings.h"

namespace ui {
namespace {

using kit::fmtPrice;
using kit::kAccent;
using kit::kBg;
using kit::kDown;
using kit::kMuted;
using kit::kText;
using kit::kUp;
using kit::setText;

char g_fiat[8] = "EUR";
lv_obj_t *g_total = nullptr;
lv_obj_t *g_status = nullptr;
lv_obj_t *g_tabview = nullptr;
lv_obj_t *g_screen = nullptr;
lv_obj_t *g_dbg = nullptr;        // hidden status screen, on the top layer while shown
lv_obj_t *g_dbg_left = nullptr;
lv_obj_t *g_dbg_right = nullptr;
uint32_t g_bar_press_tick = 0;
lv_obj_t *g_banner = nullptr;
lv_obj_t *g_chart = nullptr;
lv_chart_series_t *g_series = nullptr;
lv_obj_t *g_chart_title = nullptr;
uint32_t g_chart_gen = 0;
lv_obj_t *g_ylabel[5] = {};
lv_obj_t *g_xlabel[3] = {};
constexpr int CHART_X = 78, CHART_Y = 44, CHART_W = 712, CHART_H = 306;
// Focus screen
lv_obj_t *g_focus_sym = nullptr;
lv_obj_t *g_focus_price = nullptr;
lv_obj_t *g_focus_change = nullptr;
lv_obj_t *g_focus_range = nullptr;
lv_obj_t *g_spark = nullptr;
lv_chart_series_t *g_spark_series = nullptr;
uint32_t g_spark_gen = 0;
uint32_t g_refresh_calls = 0;
char g_last_clock[24] = "";
char g_net_note[64] = "";  // " (text)" after the wifi field, or empty
uint32_t g_chart_at = 0;
lv_obj_t *g_chart_msg = nullptr;   // over the plot: loading / could not be loaded
bool g_chart_blank = false;        // the curve is hidden behind g_chart_msg
lv_obj_t *g_banner_text = nullptr;
lv_obj_t *g_banner_clock = nullptr;

// Amounts: enough decimals for crypto, without a tail of zeros.
void fmtAmount(char *out, size_t n, double v) {
  snprintf(out, n, "%.6f", v);
  char *dot = strchr(out, '.');
  if (dot != nullptr) {
    char *end = out + strlen(out) - 1;
    while (end > dot && *end == '0') {
      *end-- = '\0';
    }
    if (end == dot) {
      *end = '\0';
    }
  }
}

void fmtMoney(char *out, size_t n, double v) {
  snprintf(out, n, "%.2f %s", v, g_fiat);
}

// A grid of labels, not lv_table. lv_table invalidates the whole object for
// any one cell change, so a single ticker tick re-rendered 800x388 px of
// text into the PSRAM framebuffer — a ~230 ms pass during which the panel's
// bounce refill, on the same core and the same PSRAM, lost the bandwidth
// race and the image drifted (m27: VSYNC steady at 25.6 ms while the
// artefact appeared). A label invalidates only itself: one cell, ~190x42 px.
constexpr int MAX_ROWS = 8;
constexpr int ROW_H = 42;
// The Portfolio gives one row to its total. The tab is 388 px high (480 less
// the 36 px status strip and the 56 px tab bar) and does not scroll: with
// the header and 8 rows the total started at 384 and was never visible
// (2026-09-06 to 2026-12-28, found by the user).
constexpr int PF_ROWS = MAX_ROWS - 1;
constexpr int PF_TOTAL_Y = (PF_ROWS + 1) * ROW_H + 6;
static_assert(PF_TOTAL_Y + 36 <= 480 - 36 - 56, "the Portfolio total must fit in the tab");

struct Grid {
  lv_obj_t *cell[MAX_ROWS + 1][4];  // row 0 is the header
  lv_obj_t *rule[MAX_ROWS + 1];
  int cols;
  int rows_shown;
};

Grid g_market, g_portfolio;

Grid makeGrid(lv_obj_t *parent, int cols, const int *widths,
              const char *const *headers) {
  Grid g = {};
  g.cols = cols;
  lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(parent, 0, LV_PART_MAIN);
  for (int r = 0; r <= MAX_ROWS; ++r) {
    int x = 0;
    for (int c = 0; c < cols; ++c) {
      lv_obj_t *l = lv_label_create(parent);
      lv_obj_set_pos(l, x + 12, r * ROW_H + 8);
      lv_obj_set_width(l, widths[c] - 16);
      lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);
      lv_obj_set_style_text_font(l, &lv_font_montserrat_24, LV_PART_MAIN);
      lv_obj_set_style_text_color(l, r == 0 ? kMuted : kText, LV_PART_MAIN);
      lv_label_set_text(l, r == 0 ? headers[c] : "");
      if (r > 0) {
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
      }
      g.cell[r][c] = l;
      x += widths[c];
    }
    // Row rule: a 1 px static object, full width, never redrawn.
    lv_obj_t *rule = lv_obj_create(parent);
    lv_obj_set_size(rule, 800, 1);
    lv_obj_set_pos(rule, 0, (r + 1) * ROW_H - 1);
    lv_obj_set_style_bg_color(rule, kMuted, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(rule, LV_OPA_30, LV_PART_MAIN);
    lv_obj_set_style_border_width(rule, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(rule, 0, LV_PART_MAIN);
    lv_obj_remove_flag(rule, LV_OBJ_FLAG_SCROLLABLE);
    if (r > 0) {
      lv_obj_add_flag(rule, LV_OBJ_FLAG_HIDDEN);
    }
    g.rule[r] = rule;
  }
  return g;
}

void showRows(Grid &g, int n) {
  if (n > MAX_ROWS) {
    n = MAX_ROWS;
  }
  if (g.rows_shown == n) {
    return;
  }
  for (int r = 1; r <= MAX_ROWS; ++r) {
    const bool show = r <= n;
    for (int c = 0; c < g.cols; ++c) {
      if (show) {
        lv_obj_remove_flag(g.cell[r][c], LV_OBJ_FLAG_HIDDEN);
      } else {
        lv_obj_add_flag(g.cell[r][c], LV_OBJ_FLAG_HIDDEN);
      }
    }
    if (show) {
      lv_obj_remove_flag(g.rule[r], LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(g.rule[r], LV_OBJ_FLAG_HIDDEN);
    }
  }
  g.rows_shown = n;
}

// What stands between a tap and the new chart. The old curve goes at once:
// left up under the new choice it looks like a tap that did nothing, or like
// the new pair's curve. Only the series is hidden, never the chart object -
// hiding that changes the page's content size and stalled the tab change
// (see onContentScroll). True while there is a message.
bool showChartLoad() {
  char sym[16];
  const net_task::ChartLoad st = net_task::chartLoad(sym, sizeof(sym));
  if (st == net_task::ChartLoad::Idle) {
    return false;
  }
  const bool failed = st == net_task::ChartLoad::Failed;
  char b[96];
  if (failed) {
    snprintf(b, sizeof(b), "%s could not be loaded.\nTap the pair in Market to try again.", sym);
  } else {
    snprintf(b, sizeof(b), net_wifi::connected() ? "Loading %s ..." : "Loading %s ...\nwaiting for the network", sym);
  }
  setText(g_chart_msg, b);
  setText(g_chart_title, sym);
  if (!g_chart_blank) {
    g_chart_blank = true;
    lv_chart_hide_series(g_chart, g_series, true);
    for (lv_obj_t *l : g_ylabel) {
      setText(l, "");
    }
    for (lv_obj_t *l : g_xlabel) {
      setText(l, "");
    }
  }
  return true;
}

// A tap on a Market row charts that pair. The row index travels in the
// label's user data; the fetch itself is queued to the net task.
void onRowTap(lv_event_t *e) {
  const int row = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  char sym[16] = "";
  {
    net_task::Lock lock;
    const market::Tick *t = market::at(static_cast<size_t>(row - 1));
    if (t != nullptr) {
      strncpy(sym, t->symbol, sizeof(sym) - 1);
    }
  }
  if (sym[0] == '\0') {
    return;
  }
  net_task::requestChart(sym);
  showChartLoad();  // now, so the tab opens with it; refresh() is up to 1 s away
  lv_tabview_set_active(g_tabview, 2, LV_ANIM_ON);
}

void refreshMarket() {
  // Copy under the lock, format outside it: the net task must not wait on
  // LVGL, and LVGL must not wait on a socket.
  market::Tick ticks[market::MAX_SYMBOLS];
  size_t n;
  {
    net_task::Lock lock;
    n = market::count();
    for (size_t i = 0; i < n; ++i) {
      ticks[i] = *market::at(i);
    }
  }
  showRows(g_market, static_cast<int>(n));
  char buf[32];
  for (size_t i = 0; i < n && i < MAX_ROWS; ++i) {
    const market::Tick &t = ticks[i];
    lv_obj_t **row = g_market.cell[i + 1];
    setText(row[0], t.symbol);
    // The pair on the chart gets the accent colour; a tap on any row charts it.
    const bool charted = strcmp(t.symbol, history::symbol()) == 0;
    lv_obj_set_style_text_color(row[0], charted ? kAccent : kText, LV_PART_MAIN);
    if (t.updated_ms == 0) {
      setText(row[1], "...");
      setText(row[2], "");
      setText(row[3], "");
      continue;
    }
    fmtPrice(buf, sizeof(buf), t.last);
    setText(row[1], buf);
    char ask[16];
    fmtPrice(buf, sizeof(buf), t.bid);
    fmtPrice(ask, sizeof(ask), t.ask);
    // Two prices with eight decimals do not fit the column; half of one
    // would read as a different price.
    if (strlen(buf) + strlen(ask) <= 17) {
      strlcat(buf, " / ", sizeof(buf));
      strlcat(buf, ask, sizeof(buf));
    } else {
      buf[0] = '\0';
    }
    setText(row[2], buf);
    snprintf(buf, sizeof(buf), "%+.2f %%", t.change_pct);
    setText(row[3], buf);
  }
}

// The total, worked out apart from the rows: the grid has PF_ROWS rows and
// the account may hold more. Summing inside the row loop left every asset
// past the eighth out of the total and out of the "unpriced" note, with
// nothing on the glass to say so (found in review, 2026-12-28).
struct PortfolioSum {
  double total;
  int not_in_total;  // no usable price, or the account table could not hold it
  int hidden;        // assets without a row
};

// value[i] is the asset in fiat, valued[i] whether it has one. `dropped` is
// account::dropped(): assets that never reached bal[] at all.
PortfolioSum sumPortfolio(const account::Balance *bal, const double *price, const bool *priced,
                          size_t n, size_t dropped, const char *fiat, double *value, bool *valued) {
  PortfolioSum s = {0.0, static_cast<int>(dropped), static_cast<int>(dropped)};
  for (size_t i = 0; i < n; ++i) {
    if (strcmp(bal[i].asset, fiat) == 0) {
      value[i] = bal[i].balance;
      valued[i] = true;
    } else if (priced[i]) {
      value[i] = bal[i].balance * price[i];
      valued[i] = true;
    } else {
      value[i] = 0.0;
      valued[i] = false;
      ++s.not_in_total;
    }
    if (valued[i]) {
      s.total += value[i];
    }
  }
  if (n > static_cast<size_t>(PF_ROWS)) {
    s.hidden += static_cast<int>(n - PF_ROWS);
  }
  return s;
}

// "Total  1234.56 EUR   +3 more   (2 not in total)". A count rather than
// "some": the assets it is about may be among the hidden ones. Width, from
// the 28 px font's advance widths on the host (kerning ignored, not seen on
// the glass): 728 px of the 788 available for a nine-digit total in a
// three-letter fiat with both notes at two digits.
void fmtTotalLine(char *out, size_t n, const PortfolioSum &s, const char *fiat) {
  int len = snprintf(out, n, "Total  %.2f %s", s.total, fiat);
  if (s.hidden > 0 && len > 0 && static_cast<size_t>(len) < n) {
    len += snprintf(out + len, n - len, "   +%d more", s.hidden);
  }
  if (s.not_in_total > 0 && len > 0 && static_cast<size_t>(len) < n) {
    snprintf(out + len, n - len, "   (%d not in total)", s.not_in_total);
  }
}

void refreshPortfolio() {
  account::Balance bal[account::MAX_ASSETS];
  double price[account::MAX_ASSETS];
  bool priced[account::MAX_ASSETS];
  double value[account::MAX_ASSETS];
  bool valued[account::MAX_ASSETS];
  size_t n, dropped;
  {
    net_task::Lock lock;
    n = account::count();
    dropped = account::dropped();
    for (size_t i = 0; i < n; ++i) {
      bal[i] = *account::at(i);
      char sym[16];
      snprintf(sym, sizeof(sym), "%s/%s", bal[i].asset, g_fiat);
      const market::Tick *t = market::find(sym);
      // A ticker message without a numeric "last" parses as 0 (market.cpp,
      // num()); that is no price, and must not count the asset as worth 0.
      priced[i] = t != nullptr && t->last > 0.0;
      price[i] = priced[i] ? t->last : 0.0;
    }
  }
  const PortfolioSum sum = sumPortfolio(bal, price, priced, n, dropped, g_fiat, value, valued);
  showRows(g_portfolio, n < static_cast<size_t>(PF_ROWS) ? static_cast<int>(n) : PF_ROWS);
  char buf[40];
  for (size_t i = 0; i < n && i < PF_ROWS; ++i) {
    const account::Balance &b = bal[i];
    lv_obj_t **row = g_portfolio.cell[i + 1];
    setText(row[0], b.asset);
    fmtAmount(buf, sizeof(buf), b.balance);
    setText(row[1], buf);
    if (valued[i]) {
      fmtMoney(buf, sizeof(buf), value[i]);
    } else {
      snprintf(buf, sizeof(buf), "-");
    }
    setText(row[2], buf);
  }
  if (!account::haveSnapshot()) {
    lv_label_set_text(g_total, "waiting for account data...");
  } else {
    char line[96];
    fmtTotalLine(line, sizeof(line), sum, g_fiat);
    if (strcmp(lv_label_get_text(g_total), line) != 0) {
      lv_label_set_text(g_total, line);
    }
  }
}

// A fired alarm takes over the bottom strip: red, full width, tap to
// acknowledge. The status line is hidden underneath it meanwhile.
void onBannerTap(lv_event_t *) {
  alarms::acknowledgeAll();
  refreshBanner();  // hide at once, not at the next 1 Hz refresh - a tap must answer immediately
}

// Integer units per price unit: a tenth of a million steps up to the price,
// whatever the price is. In cents, a coin at 0.00002 was a flat line.
float chartScale(float price) { return price > 0.0f ? 1e5f / price : 100.0f; }

// Redraw the chart only when the data changed, and not more than every
// 10 s: a full chart is a large area to render, and the live candle moves
// with every trade.
void refreshChart() {
  if (g_chart == nullptr) {
    return;
  }
  uint32_t gen;
  size_t n;
  {
    net_task::Lock lock;
    gen = history::generation();
    n = history::count();
  }
  if (showChartLoad()) {
    return;
  }
  // The 10 s are for live candles. After a load the new curve is due now:
  // holding it back left the previous pair on the glass for up to 10 s.
  if (n == 0 || (!g_chart_blank && (gen == g_chart_gen || millis() - g_chart_at < 10000))) {
    return;
  }
  if (g_chart_blank) {
    g_chart_blank = false;
    setText(g_chart_msg, "");
    lv_chart_hide_series(g_chart, g_series, false);
  }
  g_chart_gen = gen;
  g_chart_at = millis();
  // Copy under the lock, then hand LVGL the points.
  // Every STEP-th candle: 240 segments across 780 px lose nothing visible
  // and cost a third of the render — a full chart is the largest area LVGL
  // draws here.
  constexpr size_t STEP = 6;  // 120 segments: half the render of 240, still one per 6.5 px
  static int32_t pts[history::MAX_CANDLES / STEP + 1];
  float lo = 0, hi = 0, first = 0, last = 0;
  float scale = 100.0f;
  size_t m = 0;
  {
    net_task::Lock lock;
    n = history::count();
    scale = chartScale(history::closeAt(n - 1));
    for (size_t i = 0; i < n; i += STEP) {
      const float c = history::closeAt(i);
      pts[m++] = static_cast<int32_t>(c * scale);  // LVGL wants integers
      if (i == 0 || c < lo) lo = c;
      if (i == 0 || c > hi) hi = c;
    }
    // Always end on the live candle.
    last = history::closeAt(n - 1);
    if ((n - 1) % STEP != 0) { pts[m++] = static_cast<int32_t>(last * scale); }
    first = history::closeAt(0);
  }
  lv_chart_set_point_count(g_chart, static_cast<uint32_t>(m));
  const int32_t pad = static_cast<int32_t>((hi - lo) * 0.05f * scale) + 1;  // 5 % headroom
  lv_chart_set_range(g_chart, LV_CHART_AXIS_PRIMARY_Y, static_cast<int32_t>(lo * scale) - pad,
                     static_cast<int32_t>(hi * scale) + pad);
  lv_chart_set_ext_y_array(g_chart, g_series, pts);
  lv_chart_refresh(g_chart);
  // Axis labels for the range just set.
  const float ymin = (static_cast<int32_t>(lo * scale) - pad) / scale;
  const float ymax = (static_cast<int32_t>(hi * scale) + pad) / scale;
  for (int i = 0; i < 5; ++i) {
    const float v = ymax - (ymax - ymin) * i / 4.0f;
    char b[24];
    if (v >= 1000.0f) {
      snprintf(b, sizeof(b), "%.0f", v);
    } else {
      fmtPrice(b, sizeof(b), v);
    }
    setText(g_ylabel[i], b);
  }
  {
    uint32_t t0, tm, t1;
    {
      net_task::Lock lock;
      t0 = history::timeAt(0);
      tm = history::timeAt(n / 2);
      t1 = history::timeAt(n - 1);
    }
    const uint32_t ts[3] = {t0, tm, t1};
    for (int i = 0; i < 3; ++i) {
      const time_t tt = static_cast<time_t>(ts[i]);
      struct tm tmv;
      localtime_r(&tt, &tmv);  // shown in the display zone, like the clock
      char b[24];
      // Days for long spans, hours for short ones.
      const bool long_span = (t1 - t0) > 3 * 86400;
      strftime(b, sizeof(b), long_span ? "%d.%m." : "%d.%m. %H:%M", &tmv);
      setText(g_xlabel[i], b);
    }
  }
  const float pct = first > 0 ? (last - first) / first * 100.0f : 0.0f;
  const unsigned hours = static_cast<unsigned>(n) * history::intervalMin() / 60;
  // snprintf, not lv_label_set_text_fmt: LVGL's own formatter has no %f
  // unless LV_SPRINTF_USE_FLOAT is on, and printed "f f%" with garbage
  // after it — the first thing the user saw on the chart tab.
  char title[120], price[24];
  fmtPrice(price, sizeof(price), last);
  snprintf(title, sizeof(title), "%s   %s   %+.1f %% over %u h   (%u x %u min)",
           history::symbol(), price, pct, hours, static_cast<unsigned>(n),
           static_cast<unsigned>(history::intervalMin()));
  lv_label_set_text(g_chart_title, title);
}

// The chart is the most expensive thing on the glass (~100 ms a frame), and
// a swipe re-renders whatever is moving on every frame of the gesture — the
// user saw the UI go unresponsive for seconds on the chart tab. So the
// chart is hidden while the tabview content scrolls and shown again when
// the scroll ends; the gesture then paints background.
[[maybe_unused]] void onContentScroll(lv_event_t *e) {
  if (g_chart == nullptr) {
    return;
  }
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_SCROLL_BEGIN) {
    lv_obj_add_flag(g_chart, LV_OBJ_FLAG_HIDDEN);
  } else if (code == LV_EVENT_SCROLL_END) {
    lv_obj_remove_flag(g_chart, LV_OBJ_FLAG_HIDDEN);
  }
}

// Focus: the charted pair, big. Price and change every second when they
// changed; the 24 h sparkline follows the chart's history generation.
void refreshFocus() {
  if (g_focus_price == nullptr) {
    return;
  }
  market::Tick t;
  bool have = false;
  const char *sym = history::symbol();
  {
    net_task::Lock lock;
    const market::Tick *p = sym[0] ? market::find(sym) : nullptr;
    if (p != nullptr) {
      t = *p;
      have = true;
    }
  }
  if (!have) {
    setText(g_focus_sym, sym[0] ? sym : "no pair selected");
    setText(g_focus_price, "");
    setText(g_focus_change, "");
    return;
  }
  char b[48];
  setText(g_focus_sym, t.symbol);
  if (t.last >= 1000.0) {
    snprintf(b, sizeof(b), "%.0f", t.last);
  } else {
    fmtPrice(b, sizeof(b), t.last);
  }
  setText(g_focus_price, b);
  snprintf(b, sizeof(b), "%+.2f %%  24 h", t.change_pct);
  setText(g_focus_change, b);
  const lv_color_t col = t.change_pct >= 0 ? kUp : kDown;
  lv_obj_set_style_text_color(g_focus_change, col, LV_PART_MAIN);
  char bid[16], ask[16];
  fmtPrice(bid, sizeof(bid), t.bid);
  fmtPrice(ask, sizeof(ask), t.ask);
  snprintf(b, sizeof(b), "bid %s   ask %s", bid, ask);
  setText(g_focus_range, b);

  uint32_t gen;
  size_t n;
  uint16_t iv;
  {
    net_task::Lock lock;
    gen = history::generation();
    n = history::count();
    iv = history::intervalMin();
  }
  if (gen == g_spark_gen || n < 2 || iv == 0) {
    return;
  }
  g_spark_gen = gen;
  // Last 24 hours of candles, at most 120 points.
  size_t want = (24 * 60) / iv;
  if (want > 120) want = 120;
  if (want > n) want = n;
  static int32_t pts[120];
  float lo = 0, hi = 0;
  float scale = 100.0f;
  {
    net_task::Lock lock;
    scale = chartScale(history::closeAt(n - 1));
    for (size_t i = 0; i < want; ++i) {
      const float c = history::closeAt(n - want + i);
      pts[i] = static_cast<int32_t>(c * scale);
      if (i == 0 || c < lo) lo = c;
      if (i == 0 || c > hi) hi = c;
    }
  }
  lv_chart_set_point_count(g_spark, static_cast<uint32_t>(want));
  const int32_t pad = static_cast<int32_t>((hi - lo) * 0.05f * scale) + 1;
  lv_chart_set_range(g_spark, LV_CHART_AXIS_PRIMARY_Y, static_cast<int32_t>(lo * scale) - pad,
                     static_cast<int32_t>(hi * scale) + pad);
  lv_chart_set_series_color(g_spark, g_spark_series, col);
  lv_chart_set_ext_y_array(g_spark, g_spark_series, pts);
  lv_chart_refresh(g_spark);
}

void refreshStatus() {
  char clock[24] = "--:--:--";
  if (time_sync::timeKnown()) {
    const time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);  // the configured zone; %Z names it (CET, CEST, ...)
    strftime(clock, sizeof(clock), "%H:%M:%S %Z", &t);
  }
  strncpy(g_last_clock, clock, sizeof(g_last_clock) - 1);
  const uint32_t mhb = market::heartbeatAgeMs();
  const uint32_t ahb = account::heartbeatAgeMs();
  char al[32] = "";
  if (alarms::count() > 0) {
    unsigned armed = 0;
    for (size_t i = 0; i < alarms::count(); ++i) {
      armed += alarms::at(i)->state == alarms::State::ARMED;
    }
    snprintf(al, sizeof(al), "   alarms %u armed", armed);
  }
  lv_label_set_text_fmt(
      g_status, "%s   wifi %s%s   market %s   account %s%s%s%s", clock,
      net_wifi::connected() ? "ok" : "DOWN", g_net_note,
      market::connected() ? (mhb < 5000 ? "live" : "stale") : "down",
      account::connected() ? (ahb < 5000 ? "live" : "stale") : "down",
      account::lastError()[0] ? "   " : "", account::lastError(), al);
}


// ---- hidden status screen ------------------------------------------------
// What the 10-s serial report says, on the glass: for the day the USB cable
// is not plugged in. Opened by holding a finger ~5 s on the tab bar, closed
// by a tap. Deliberately no secrets and no balances.
constexpr uint32_t DBG_HOLD_MS = 5000;

void dbgClose(lv_event_t *) {
  if (g_dbg != nullptr) {
    lv_obj_delete(g_dbg);
    g_dbg = nullptr;
    g_dbg_left = nullptr;
    g_dbg_right = nullptr;
  }
}

void refreshDebug() {
  if (g_dbg == nullptr) {
    return;
  }
  char buf[1024];
  size_t n = 0;
  const uint32_t up = millis() / 1000;
  uint32_t a = 0, b = 0, c = 0;
  int32_t x = 0, y = 0;
  n += snprintf(buf + n, sizeof(buf) - n, "build %s (%s)\n", BUILD_REV, BUILD_DATE);
  n += snprintf(buf + n, sizeof(buf) - n, "uptime %lud %02lu:%02lu:%02lu\n", static_cast<unsigned long>(up / 86400),
                static_cast<unsigned long>(up / 3600 % 24), static_cast<unsigned long>(up / 60 % 60),
                static_cast<unsigned long>(up % 60));
  n += snprintf(buf + n, sizeof(buf) - n, "heap int free %u  largest %u\n         low-water %u\n",
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
  n += snprintf(buf + n, sizeof(buf) - n, "psram free %u\n", static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
  const char *src = time_sync::source() == time_sync::Source::SNTP ? "SNTP" : (time_sync::source() == time_sync::Source::RTC ? "RTC" : "none");
  n += snprintf(buf + n, sizeof(buf) - n, "time %s  %s\n", src, g_last_clock);
  n += snprintf(buf + n, sizeof(buf) - n, "panel pclk %lu Hz  vsync %lu\n  fb-complete %lu  gap max %lu us\n",
                static_cast<unsigned long>(display::configuredPclkHz()), static_cast<unsigned long>(display::vsyncCount()),
                static_cast<unsigned long>(display::frameBufCompleteCount()), static_cast<unsigned long>(display::vsyncGapMaxUs(false)));
  lvgl_port::refreshProbe(&a, &b, &c, false);
  n += snprintf(buf + n, sizeof(buf) - n, "lvgl presents %lu  cycles %lu\n  by-event %lu  timeouts %lu  flushes %lu\n",
                static_cast<unsigned long>(lvgl_port::presentCount()), static_cast<unsigned long>(lvgl_port::refreshCycles()),
                static_cast<unsigned long>(lvgl_port::presentsByEvent()), static_cast<unsigned long>(lvgl_port::presentTimeouts()),
                static_cast<unsigned long>(lvgl_port::flushCount()));
  lvgl_port::touchStats(&a, &b, &x, &y, false);
  n += snprintf(buf + n, sizeof(buf) - n, "touch polls %lu  pressed %lu\n  last %ld,%ld  read max %lu us\n",
                static_cast<unsigned long>(a), static_cast<unsigned long>(b), static_cast<long>(x), static_cast<long>(y),
                static_cast<unsigned long>(lvgl_port::touchReadMaxUs(false)));
  n += snprintf(buf + n, sizeof(buf) - n, "ui refresh calls %lu", static_cast<unsigned long>(g_refresh_calls));
  lv_label_set_text(g_dbg_left, buf);

  n = 0;
  n += snprintf(buf + n, sizeof(buf) - n, "wifi %s  %s  %d dBm\n", net_wifi::connected() ? "up" : "DOWN", net_wifi::ipAddress(), net_wifi::rssiDbm());
  const uint32_t mhb = market::heartbeatAgeMs();
  n += snprintf(buf + n, sizeof(buf) - n, "market %s  hb %lu ms\n  reconnects %lu\n", market::connected() ? "up" : "DOWN",
                static_cast<unsigned long>(mhb == UINT32_MAX ? 0 : mhb), static_cast<unsigned long>(market::reconnects()));
  const uint32_t ahb = account::heartbeatAgeMs();
  n += snprintf(buf + n, sizeof(buf) - n, "account %s  hb %lu ms\n  reconnects %lu  tokens %lu\n", account::connected() ? "up" : "DOWN",
                static_cast<unsigned long>(ahb == UINT32_MAX ? 0 : ahb), static_cast<unsigned long>(account::reconnects()),
                static_cast<unsigned long>(account::tokensFetched()));
  if (account::lastError()[0] != '\0') {
    n += snprintf(buf + n, sizeof(buf) - n, "  %.60s\n", account::lastError());
  }
  n += snprintf(buf + n, sizeof(buf) - n, "history %s  %u x %u min%s\n", history::symbol(), static_cast<unsigned>(history::count()),
                static_cast<unsigned>(history::intervalMin()), history::loading() ? "  (loading)" : "");
  size_t armed = 0;
  for (size_t i = 0; i < alarms::count(); ++i) {
    if (alarms::at(i)->state == alarms::State::ARMED) {
      ++armed;
    }
  }
  n += snprintf(buf + n, sizeof(buf) - n, "alarms %u  armed %u  fired %u\n  DO0 %s  DO1 %s\n", static_cast<unsigned>(alarms::count()),
                static_cast<unsigned>(armed), static_cast<unsigned>(alarms::firedCount()), alarms::outputAsserted(0) ? "ON" : "off",
                alarms::outputAsserted(1) ? "ON" : "off");
  n += snprintf(buf + n, sizeof(buf) - n, "nonce nvs writes %lu\n", static_cast<unsigned long>(nonce::flashWrites()));
  net_task::lockStats(&a, &b, false);
  n += snprintf(buf + n, sizeof(buf) - n, "lock max wait %lu us  hold %lu us\n", static_cast<unsigned long>(a), static_cast<unsigned long>(b));
  n += snprintf(buf + n, sizeof(buf) - n, "\n(counters since the last serial report)\ntap anywhere to close");
  lv_label_set_text(g_dbg_right, buf);
}

void dbgOpen() {
  if (g_dbg != nullptr) {
    return;
  }
  g_dbg = lv_obj_create(lv_layer_top());
  lv_obj_set_size(g_dbg, 800, 480);
  lv_obj_set_pos(g_dbg, 0, 0);
  lv_obj_set_style_bg_color(g_dbg, LV_COLOR_MAKE(0x05, 0x08, 0x10), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(g_dbg, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(g_dbg, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(g_dbg, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(g_dbg, 12, LV_PART_MAIN);
  lv_obj_remove_flag(g_dbg, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(g_dbg, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(g_dbg, dbgClose, LV_EVENT_CLICKED, nullptr);

  lv_obj_t *title = lv_label_create(g_dbg);
  lv_obj_set_style_text_font(title, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(title, kAccent, LV_PART_MAIN);
  lv_label_set_text(title, "status");
  lv_obj_set_pos(title, 0, 0);

  g_dbg_left = lv_label_create(g_dbg);
  lv_obj_set_style_text_font(g_dbg_left, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_dbg_left, kText, LV_PART_MAIN);
  lv_obj_set_width(g_dbg_left, 380);
  lv_obj_set_pos(g_dbg_left, 0, 32);
  g_dbg_right = lv_label_create(g_dbg);
  lv_obj_set_style_text_font(g_dbg_right, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_dbg_right, kText, LV_PART_MAIN);
  lv_obj_set_width(g_dbg_right, 380);
  lv_obj_set_pos(g_dbg_right, 396, 32);

  refreshDebug();
}

// On the tab buttons. LVGL's own long-press fires at 400 ms; the hold we
// want is much longer, so count from PRESSED on the repeat events.
void tabBarHold(lv_event_t *e) {
  const lv_event_code_t code = lv_event_get_code(e);
  if (code == LV_EVENT_PRESSED) {
    g_bar_press_tick = lv_tick_get();
  } else if (code == LV_EVENT_LONG_PRESSED_REPEAT && g_dbg == nullptr &&
             lv_tick_elaps(g_bar_press_tick) >= DBG_HOLD_MS) {
    dbgOpen();
    // Swallow the release, or the button under the finger still switches tabs.
    lv_indev_wait_release(lv_indev_active());
  }
}

}  // namespace

bool begin(const char *fiat, bool load) {
  strncpy(g_fiat, fiat, sizeof(g_fiat) - 1);
  lv_obj_t *scr = lv_obj_create(nullptr);  // not loaded here: boot fades to it
  g_screen = scr;
  lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(scr, kBg, LV_PART_MAIN);

  lv_obj_t *tv = lv_tabview_create(scr);
  g_tabview = tv;
  lv_tabview_set_tab_bar_position(tv, LV_DIR_TOP);
  lv_tabview_set_tab_bar_size(tv, 56);
  // No slide animation. A full 800x388 redraw per frame runs at ~2 fps on
  // the software rasteriser with 10-line buffers; the user saw exactly
  // that. Switching is instant; a swipe still works, its snap is just
  // immediate.
  // 150 ms: at 0 the swipe's scroll-snap never completed and swiping stopped
  // working; at the default the slide ran for a second at 2 fps.
  lv_obj_set_style_anim_duration(tv, 150, LV_PART_MAIN);
  lv_obj_set_size(tv, 800, 480 - 36);
  lv_obj_set_style_bg_color(tv, kBg, LV_PART_MAIN);
  lv_obj_t *bar = lv_tabview_get_tab_bar(tv);
  lv_obj_set_style_bg_color(bar, kBg, LV_PART_MAIN);
  lv_obj_set_style_text_font(bar, &lv_font_montserrat_24, LV_PART_MAIN);
  lv_obj_set_style_text_color(bar, kText, LV_PART_MAIN);

  lv_obj_t *tab_m = lv_tabview_add_tab(tv, "Market");
  lv_obj_t *tab_p = lv_tabview_add_tab(tv, "Portfolio");
  lv_obj_t *tab_c = lv_tabview_add_tab(tv, "Chart");
  lv_obj_t *tab_f = lv_tabview_add_tab(tv, "Focus");
  lv_obj_t *tab_a = lv_tabview_add_tab(tv, "Alarms");
  lv_obj_t *tab_s = lv_tabview_add_tab(tv, "Settings");
  for (uint32_t i = 0; i < lv_obj_get_child_count(bar); ++i) {
    lv_obj_t *btn = lv_obj_get_child(bar, i);
    lv_obj_add_event_cb(btn, tabBarHold, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(btn, tabBarHold, LV_EVENT_LONG_PRESSED_REPEAT, nullptr);
  }
  for (lv_obj_t *tab : {tab_f, tab_a, tab_s}) {
    lv_obj_set_style_bg_color(tab, kBg, LV_PART_MAIN);
    lv_obj_set_style_pad_all(tab, 0, LV_PART_MAIN);
    lv_obj_remove_flag(tab, LV_OBJ_FLAG_SCROLLABLE);
  }
  // Focus
  g_focus_sym = lv_label_create(tab_f);
  lv_obj_set_style_text_font(g_focus_sym, &lv_font_montserrat_28, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_focus_sym, kMuted, LV_PART_MAIN);
  lv_obj_set_pos(g_focus_sym, 24, 18);
  g_focus_price = lv_label_create(tab_f);
  lv_obj_set_style_text_font(g_focus_price, &lv_font_montserrat_48, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_focus_price, kText, LV_PART_MAIN);
  lv_obj_set_width(g_focus_price, 752);
  lv_obj_set_style_text_align(g_focus_price, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  lv_obj_set_pos(g_focus_price, 24, 70);
  g_focus_change = lv_label_create(tab_f);
  lv_obj_set_style_text_font(g_focus_change, &lv_font_montserrat_28, LV_PART_MAIN);
  lv_obj_set_width(g_focus_change, 752);
  lv_obj_set_style_text_align(g_focus_change, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  lv_obj_set_pos(g_focus_change, 24, 136);
  g_focus_range = lv_label_create(tab_f);
  lv_obj_set_style_text_font(g_focus_range, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_focus_range, kMuted, LV_PART_MAIN);
  lv_obj_set_width(g_focus_range, 752);
  lv_obj_set_style_text_align(g_focus_range, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  lv_obj_set_pos(g_focus_range, 24, 176);
  g_spark = lv_chart_create(tab_f);
  lv_obj_set_pos(g_spark, 24, 216);
  lv_obj_set_size(g_spark, 752, 150);
  lv_chart_set_type(g_spark, LV_CHART_TYPE_LINE);
  lv_chart_set_div_line_count(g_spark, 0, 0);
  lv_obj_set_style_bg_opa(g_spark, LV_OPA_TRANSP, LV_PART_MAIN);
  lv_obj_set_style_border_width(g_spark, 0, LV_PART_MAIN);
  lv_obj_set_style_size(g_spark, 0, 0, LV_PART_INDICATOR);
  lv_obj_set_style_line_width(g_spark, 3, LV_PART_ITEMS);
  g_spark_series = lv_chart_add_series(g_spark, kAccent, LV_CHART_AXIS_PRIMARY_Y);
  for (lv_obj_t *l : {g_focus_sym, g_focus_price, g_focus_change, g_focus_range}) {
    lv_label_set_text(l, "");
  }
  ui_alarms::build(tab_a);
  ui_settings::build(tab_s);
  lv_obj_set_style_bg_color(tab_m, kBg, LV_PART_MAIN);
  lv_obj_set_style_bg_color(tab_p, kBg, LV_PART_MAIN);
  lv_obj_set_style_bg_color(tab_c, kBg, LV_PART_MAIN);
  lv_obj_set_style_pad_all(tab_m, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(tab_p, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(tab_c, 0, LV_PART_MAIN);
  lv_obj_remove_flag(tab_c, LV_OBJ_FLAG_SCROLLABLE);

  g_chart_title = lv_label_create(tab_c);
  lv_obj_set_style_text_font(g_chart_title, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_chart_title, kText, LV_PART_MAIN);
  lv_obj_set_pos(g_chart_title, 12, 8);
  lv_obj_set_width(g_chart_title, 776);
  lv_label_set_long_mode(g_chart_title, LV_LABEL_LONG_CLIP);
  lv_label_set_text(g_chart_title, "loading history...");

  g_chart = lv_chart_create(tab_c);
  lv_obj_set_pos(g_chart, CHART_X, CHART_Y);
  lv_obj_set_size(g_chart, CHART_W, CHART_H);
  // Axes: LVGL 9's chart draws no ticks or labels of its own. Five price
  // labels sit on the five horizontal division lines (top edge, three
  // between, bottom edge), three time labels under the plot. Without them
  // the chart was a trend line, as the user said.
  for (int i = 0; i < 5; ++i) {
    lv_obj_t *l = lv_label_create(tab_c);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, kMuted, LV_PART_MAIN);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_width(l, CHART_X - 12);
    lv_obj_set_pos(l, 4, CHART_Y + (CHART_H - 1) * i / 4 - 8);
    lv_label_set_text(l, "");
    g_ylabel[i] = l;
  }
  for (int i = 0; i < 3; ++i) {
    lv_obj_t *l = lv_label_create(tab_c);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, kMuted, LV_PART_MAIN);
    lv_obj_set_style_text_align(l, i == 0 ? LV_TEXT_ALIGN_LEFT : (i == 1 ? LV_TEXT_ALIGN_CENTER : LV_TEXT_ALIGN_RIGHT), LV_PART_MAIN);
    lv_obj_set_width(l, 160);
    lv_obj_set_pos(l, CHART_X + (i == 0 ? 0 : (i == 1 ? CHART_W / 2 - 80 : CHART_W - 160)), CHART_Y + CHART_H + 4);
    lv_label_set_text(l, "");
    g_xlabel[i] = l;
  }
  lv_chart_set_type(g_chart, LV_CHART_TYPE_LINE);
  lv_chart_set_update_mode(g_chart, LV_CHART_UPDATE_MODE_SHIFT);
  lv_chart_set_div_line_count(g_chart, 5, 8);
  lv_obj_set_style_bg_color(g_chart, kBg, LV_PART_MAIN);
  lv_obj_set_style_border_color(g_chart, kMuted, LV_PART_MAIN);
  lv_obj_set_style_border_opa(g_chart, LV_OPA_40, LV_PART_MAIN);
  lv_obj_set_style_radius(g_chart, 0, LV_PART_MAIN);
  lv_obj_set_style_line_color(g_chart, kMuted, LV_PART_MAIN);
  lv_obj_set_style_line_opa(g_chart, LV_OPA_20, LV_PART_MAIN);
  lv_obj_set_style_size(g_chart, 0, 0, LV_PART_INDICATOR);  // no point markers
  lv_obj_set_style_line_width(g_chart, 2, LV_PART_ITEMS);
  g_series = lv_chart_add_series(g_chart, kAccent, LV_CHART_AXIS_PRIMARY_Y);
  g_chart_msg = lv_label_create(tab_c);
  lv_obj_set_style_text_font(g_chart_msg, &lv_font_montserrat_28, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_chart_msg, kText, LV_PART_MAIN);
  lv_obj_set_style_text_align(g_chart_msg, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
  lv_obj_set_pos(g_chart_msg, CHART_X, CHART_Y + CHART_H / 2 - 36);
  lv_obj_set_width(g_chart_msg, CHART_W);
  lv_label_set_text(g_chart_msg, "");
  lv_obj_t *content = lv_tabview_get_content(tv);
  // NOT hiding the chart while scrolling (onContentScroll is kept for
  // reference but not registered): hiding an object changes the page's
  // content size mid-scroll, and the build that did it produced ~30 s
  // stalls in transitions to and from the chart tab with the clock
  // advancing in jumps. At 120 points and without momentum a swipe frame
  // with the chart visible costs ~50 ms, which is acceptable.
  // No momentum, no elastic overscroll on the tab content. A full content
  // render costs ~90 ms in direct mode, and a swipe with momentum keeps the
  // content moving — and re-rendered every frame — for up to a second: fifty
  // frames at 90 ms was the "stuck for seconds after a swipe" the user hit.
  // Without momentum a swipe snaps at once: the 150 ms animation, two frames.
  lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLL_MOMENTUM);
  lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLL_ELASTIC);

  static const int mw[4] = {200, 190, 260, 150};
  static const char *const mh[4] = {"Pair", "Last", "Bid / Ask", "24 h"};
  g_market = makeGrid(tab_m, 4, mw, mh);
  for (int r = 1; r <= MAX_ROWS; ++r) {
    for (int c = 0; c < 4; ++c) {
      lv_obj_add_flag(g_market.cell[r][c], LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(g_market.cell[r][c], onRowTap, LV_EVENT_CLICKED,
                          reinterpret_cast<void *>(static_cast<intptr_t>(r)));
    }
  }

  static const int pw[3] = {200, 290, 310};
  static const char *const ph[3] = {"Asset", "Amount", "Value"};
  g_portfolio = makeGrid(tab_p, 3, pw, ph);
  g_total = lv_label_create(tab_p);
  lv_obj_set_style_text_font(g_total, &lv_font_montserrat_28, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_total, kText, LV_PART_MAIN);
  lv_obj_set_pos(g_total, 12, PF_TOTAL_Y);
  lv_label_set_text(g_total, "waiting for account data...");

  g_status = lv_label_create(scr);
  lv_obj_set_style_text_font(g_status, &lv_font_montserrat_14, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_status, kMuted, LV_PART_MAIN);
  // Fixed width: a content-sized label changes size with its text, and a
  // size change marks the screen's layout dirty. Nothing should re-layout
  // because the clock ticked.
  lv_obj_set_width(g_status, 776);
  lv_label_set_long_mode(g_status, LV_LABEL_LONG_CLIP);
  lv_obj_align(g_status, LV_ALIGN_BOTTOM_LEFT, 12, -10);
  lv_label_set_text(g_status, "starting...");

  g_banner = lv_obj_create(scr);
  lv_obj_set_size(g_banner, 800, 480 - kit::BANNER_Y);
  lv_obj_align(g_banner, LV_ALIGN_BOTTOM_LEFT, 0, 0);
  lv_obj_set_style_bg_color(g_banner, kit::kRed, LV_PART_MAIN);
  lv_obj_set_style_border_width(g_banner, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(g_banner, 0, LV_PART_MAIN);
  lv_obj_set_style_pad_all(g_banner, 0, LV_PART_MAIN);
  lv_obj_remove_flag(g_banner, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(g_banner, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(g_banner, onBannerTap, LV_EVENT_CLICKED, nullptr);
  g_banner_text = lv_label_create(g_banner);
  lv_obj_set_style_text_font(g_banner_text, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_banner_text, kText, LV_PART_MAIN);
  lv_obj_set_pos(g_banner_text, 20, 10);
  lv_obj_set_width(g_banner_text, 480);
  lv_label_set_long_mode(g_banner_text, LV_LABEL_LONG_CLIP);
  g_banner_clock = lv_label_create(g_banner);
  lv_obj_set_style_text_font(g_banner_clock, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_set_style_text_color(g_banner_clock, kText, LV_PART_MAIN);
  lv_obj_set_style_text_align(g_banner_clock, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
  lv_obj_set_pos(g_banner_clock, 504, 10);
  lv_obj_set_width(g_banner_clock, 276);
  lv_label_set_text(g_banner_clock, "");
  lv_label_set_text(g_banner_text, "");
  lv_obj_add_flag(g_banner, LV_OBJ_FLAG_HIDDEN);
  kit::begin(scr, g_banner);
  if (load) {
    lv_screen_load(scr);
  }
  return true;
}

void refresh() {
  ++g_refresh_calls;
  refreshMarket();
  refreshPortfolio();
  refreshStatus();
  refreshBanner();
  refreshChart();
  refreshFocus();
  ui_alarms::refresh();
  ui_settings::refresh();
  kit::tick();
  refreshDebug();
}

void refreshBanner() {
  const size_t fired = alarms::firedCount();
  if (fired == 0) {
    if (!lv_obj_has_flag(g_banner, LV_OBJ_FLAG_HIDDEN)) {
      lv_obj_add_flag(g_banner, LV_OBJ_FLAG_HIDDEN);
      lv_obj_remove_flag(g_status, LV_OBJ_FLAG_HIDDEN);
    }
    return;
  }
  char line[160];
  size_t n = 0;
  for (size_t i = 0; i < alarms::count() && n + 60 < sizeof(line); ++i) {
    const alarms::Status *a = alarms::at(i);
    if (a->state != alarms::State::FIRED) {
      continue;
    }
    char level[24];
    fmtPrice(level, sizeof(level), a->level);
    n += snprintf(line + n, sizeof(line) - n, "%s%s %s %s", n ? ",  " : "", a->pair, a->above ? "above" : "below", level);
  }
  // The banner covers the status line, so it carries the clock itself: the
  // observer must always be able to tell a live display from a frozen one.
  char clock[40] = "Tap to confirm all";
  if (time_sync::timeKnown()) {
    const time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    strftime(clock, sizeof(clock), "Tap to confirm all   %H:%M:%S", &t);
  }
  setText(g_banner_text, line);
  setText(g_banner_clock, clock);
  if (lv_obj_has_flag(g_banner, LV_OBJ_FLAG_HIDDEN)) {
    lv_obj_add_flag(g_status, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(g_banner, LV_OBJ_FLAG_HIDDEN);
  }
}

size_t syncSymbols() {
  // Shown first what was chosen, then what an alarm needs: if the table is
  // full, an asset without a value is the smaller loss.
  static char want[config_store::MAX_WATCH + config_store::MAX_ALARMS + 1 + account::MAX_ASSETS][market::SYMBOL_LEN];
  size_t n = 0;
  auto put = [&n](const char *s) {
    if (s[0] != '\0' && strlen(s) < market::SYMBOL_LEN) {
      strlcpy(want[n++], s, market::SYMBOL_LEN);
    }
  };
  const config_store::Values &cfg = config_store::values();
  for (uint8_t i = 0; i < cfg.watch_count; ++i) {
    put(cfg.watch[i]);
  }
  for (size_t i = 0; i < alarms::count(); ++i) {
    put(alarms::at(i)->pair);
  }
  put(ui_alarms::draftPair());
  {
    net_task::Lock lock;  // the net task rewrites the table in a snapshot
    n += static_cast<size_t>(valuationSymbols(&want[n], account::MAX_ASSETS));
  }
  const size_t refused = market::setSymbols(want, n);
  // A pair that is gone from everywhere does not stay on the chart.
  char charted[market::SYMBOL_LEN];
  net_task::chartLoad(charted, sizeof(charted));
  bool kept = charted[0] == '\0';
  for (size_t i = 0; i < n; ++i) {
    kept = kept || strcmp(want[i], charted) == 0;
  }
  if (!kept && n > 0) {
    net_task::requestChart(want[0]);
  }
  refreshMarket();
  return refused;
}

void setFiat(const char *fiat) {
  strlcpy(g_fiat, fiat, sizeof(g_fiat));
  syncSymbols();
  refreshPortfolio();
}

void scrollDiag(int *content_x, int *table_x, int *table_y) {
  lv_obj_t *content = lv_tabview_get_content(g_tabview);
  *content_x = static_cast<int>(lv_obj_get_scroll_x(content));
  *table_x = 0;  // no scrollable table any more
  *table_y = 0;
}

void setNetNote(const char *note) {
  if (note == nullptr || note[0] == '\0') {
    g_net_note[0] = '\0';
  } else {
    snprintf(g_net_note, sizeof(g_net_note), " (%s)", note);
  }
}

void *screen() { return g_screen; }
bool debugShown() { return g_dbg != nullptr; }
uint32_t refreshCalls() { return g_refresh_calls; }
const char *lastClockText() { return g_last_clock; }

int valuationSymbols(char out[][16], int max) {
  int n = 0;
  for (size_t i = 0; i < account::count() && n < max; ++i) {
    const account::Balance *b = account::at(i);
    if (strcmp(b->asset, g_fiat) == 0) {
      continue;
    }
    snprintf(out[n++], 16, "%s/%s", b->asset, g_fiat);
  }
  return n;
}

}  // namespace ui
