// Every pair Kraken trades right now, for picking one on the glass. Fetched
// on first use (AssetPairs, ~670 KB, streamed; only the names are kept, in
// PSRAM) and kept until the next reset. Not built in: Kraken adds and drops
// pairs all the time.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace pairs {

constexpr size_t NAME_LEN = 16;

enum class State : uint8_t { Idle, Loading, Ready, Failed };
State state();
const char *lastError();

// From the UI task: fetch the list unless it is there or on its way.
void request();

// On the net task. Blocks for the length of the download.
void loop();

// The best matches for what was typed, upper case. A name that starts with it
// comes before one that contains it, `fiat` before other quotes. Returns the
// number written; *total is how many match. Ready only.
size_t search(const char *typed, const char *fiat, char (*out)[NAME_LEN], size_t max, size_t *total);

// One downloaded byte; true when the list is complete. Exposed for the tests.
struct Parser {
  char (*names)[NAME_LEN];
  size_t cap, count;
  int depth;
  bool in_string;
  size_t n;
  char cur[24], prev[24], name[24];
  bool feed(char c);
};

}  // namespace pairs
