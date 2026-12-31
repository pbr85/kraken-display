// The tabs, on the m20 LVGL port. Alarms and Settings have files of their own
// (ui_alarms, ui_settings), and the pages over the tabs are kit pages.
//
// Market: one row per watched symbol — last, bid/ask, 24 h change.
// Portfolio: one row per held asset — amount, value in one currency —
// and the total. Valuation is the simplest thing that is honest: each
// asset is priced from the "<ASSET>/<fiat>" ticker, the fiat itself counts
// 1:1, and an asset with no such pair shows "—" and is left out of the
// total rather than guessed. Kraken's own cross-rates and any conversion
// through a third currency are recorded in SPEC as a later stage.
//
// Nothing here fetches anything. refresh() reads the market and account
// tables and rewrites cells; LVGL redraws what changed.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ui {

// display, touch and lvgl_port must be up. Fiat is e.g. "EUR". Builds the
// UI on its own screen without loading it; screen() returns it so the boot
// screen can fade to it.
bool begin(const char *fiat, bool load = true);
void *screen();

// Makes the market feed carry what the watchlist, the alarms and the account
// need, and nothing else. After every change to one of them. Returns how many
// pairs did not fit.
size_t syncSymbols();

// The currency the portfolio is valued in, changed on the glass.
void setFiat(const char *fiat);

// Now, not at the next refresh(): a tap must answer at once.
void refreshBanner();

// The hidden status screen: a finger held ~5 s on the tab bar opens it, a tap
// anywhere closes it. Counters only — no secrets, no balances.
bool debugShown();

// Call about once a second from the main loop.
void refresh();

// What the network bring-up is doing while it is not up, shown in brackets
// after the status line's wifi field ("wifi DOWN (retrying, next restart in 42 s)").
// nullptr or "" removes it. Copied; call from the UI task.
void setNetNote(const char *note);

// Diagnostics: refresh() calls so far, and the clock text last written.
uint32_t refreshCalls();
const char *lastClockText();

// Symbols the portfolio needs priced, so the caller can add them to market.
// Returns the number written into out[]; each is "<ASSET>/<fiat>".
int valuationSymbols(char out[][16], int max);

// Diagnostic: scroll offset of the tabview's content and the Market
// table's own scroll, in pixels. A flicker that a swipe cures and a tap
// does not suggests a position that only a swipe changes.
void scrollDiag(int *content_x, int *table_x, int *table_y);

}  // namespace ui
