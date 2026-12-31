// Price alarms driving the isolated outputs DO0/DO1 (m19).
//
// An alarm is a pair, a direction and a level
// ("alarm = BTC/EUR above 100000 do0"), and an output or none. Its state:
//
//   ARMED  --condition true-->  FIRED   output asserted, LATCHED
//   FIRED  --acknowledge-->     ACKED   output released
//   ACKED  --condition false--> ARMED
//
// Two decisions in that diagram. The latch: a fired alarm keeps its output
// on until a person acknowledges it, because an output that follows the
// price tick by tick would chatter a relay at the threshold and would be
// off again before anyone looked. And re-arming only after the price has
// crossed back: an acknowledged alarm must not fire again on the very next
// tick just because the price is still where it was.
//
// The outputs are the OR of every FIRED alarm on that channel, driven from
// one task only (the UI loop, where evaluate() runs), through the CH422G's
// open-drain register. Reading the inputs back is deliberately not done
// here — that costs a bus-wide direction flip (m12) and belongs in a test.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "drivers/config_store.h"

namespace alarms {

enum class State : uint8_t { ARMED, FIRED, ACKED };

struct Status {
  char pair[config_store::MAX_PAIR];
  float level;
  bool above;
  uint8_t output;  // 0, 1 or config_store::NO_OUTPUT
  State state;
  uint32_t fired_at;  // epoch of the last FIRED, 0 if the clock was unknown
  double last_price;  // what the last evaluation saw; 0 if never
};

// Takes the alarms from the configuration. Outputs start released.
void begin(const config_store::Values &cfg);

// Adds one at runtime (the self-test uses this). False when full.
bool add(const char *pair, bool above, float level, uint8_t output);

// Replaces one. It starts ARMED again, its output released.
bool set(size_t i, const char *pair, bool above, float level, uint8_t output);

// Evaluate against the market table; call about once a second from the
// task that owns the expander. Drives the outputs.
void evaluate();

// FIRED -> ACKED for all, outputs released.
void acknowledgeAll();
void acknowledge(size_t i);

// Remove one (by index); its output is released if it was fired.
bool remove(size_t i);

// Stores the alarms with the other settings in flash. False with
// lastError() if that failed; the alarms then last until the next reset.
bool save();
const char *lastError();

// Event history, newest first. Kept in RAM only; 20 entries.
enum class Event : uint8_t { FIRED, ACKED, REARMED };
struct HistoryEntry {
  uint32_t epoch;  // 0 if the clock was unknown
  char pair[config_store::MAX_PAIR];
  float level;
  bool above;
  uint8_t output;
  float price;
  Event event;
};
constexpr size_t HISTORY = 20;
size_t historyCount();
const HistoryEntry *historyAt(size_t newest_first_index);

size_t count();
const Status *at(size_t i);
size_t firedCount();
bool outputAsserted(uint8_t output);

}  // namespace alarms
