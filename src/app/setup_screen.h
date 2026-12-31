// The glass side of the setup WiFi: the QR codes, what the phone should do
// next, and the result. Follows setup_portal::status(); owns no state of the
// session itself.

#pragma once

#include <stdint.h>

namespace setup_screen {

enum class Mode : uint8_t {
  Test,        // m30: opens and closes the portal itself, stores nothing
  FirstStart,  // no settings yet: offers the card, cannot be cancelled
  Change,      // settings exist: can be cancelled
};

// Builds the screen and loads it. LVGL must be up. `notice` is shown on the
// first page, or null; it must stay valid.
void begin(Mode mode = Mode::Test, const char *notice = nullptr);

// What a person asked for since the last call; not used in Mode::Test.
enum class Action : uint8_t { None, Open, Card, Cancel, Finish };
Action takeAction();

// Call about four times a second. Rebuilds the page only when the state
// changes; in between only the countdown label is written.
void refresh();

}  // namespace setup_screen
