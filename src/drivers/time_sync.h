// Wall-clock time: SNTP over WiFi, bridged to the PCF85063 RTC.
//
// Two sources, ranked. SNTP is authoritative. The RTC is a convenience that
// lets the clock be plausible before WiFi is up — and only when the chip
// says its oscillator never stopped (m15: the OS flag is the one honest
// signal it gives). On this board as it stands no backup is fitted, so after
// a power cut the RTC reports 2000-01-01 with the OS flag set, and this
// module reports the time as unknown rather than believing it.
//
// Everything here is UTC: the RTC is written in UTC and the system clock
// counts UTC seconds. The process-wide TZ only affects localtime(); this
// module never uses it (its RTC conversion is its own days-from-civil
// arithmetic), so the UI may set any zone for display without touching
// the nonce, the RTC or the candle times.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace time_sync {

enum class Source { NONE, RTC, SNTP };

// Seeds the system clock from the RTC if the RTC is trustworthy: oscillator
// never stopped, and the date is plausible (after 2020 — the chip's reset
// default is 2000-01-01, which is rejected). Call before WiFi is up.
Source seedFromRtc();

// Starts SNTP and waits up to timeout_ms for the first sync. On success the
// RTC is written from the synced clock, which is also the one moment its OS
// flag is legitimately cleared. Requires WiFi.
bool syncSntp(uint32_t timeout_ms, const char *server = "pool.ntp.org");

// The same in two halves, for a caller that cannot block. startSntp()
// (re)starts the client and returns at once; calling it again stops the
// running client first, so there is never a second one. pollSntp() is false
// until a sync has arrived; the first call after that makes SNTP the source
// and writes the RTC, once per start, and every later call just returns
// true. After a syncSntp() that timed out the client is still running, so
// polling picks up the late answer without a restart.
void startSntp(const char *server = "pool.ntp.org");
bool pollSntp();

// Called instead of delay(50) inside syncSntp()'s wait; see net_wifi::setWaitHook.
void setWaitHook(void (*fn)());

// The best source so far. Only SNTP is good enough to derive a nonce from;
// see nonce.h for why the RTC is not.
Source source();
bool timeKnown();  // source() != NONE

// Milliseconds since the epoch, UTC. 0 when the time is unknown.
int64_t epochMs();

// Display zone as a POSIX TZ rule, e.g. "CET-1CEST,M3.5.0,M10.5.0/3".
// Well-known names are mapped (see zoneRule); anything else is taken as a
// rule verbatim. Affects localtime() only.
void setZone(const char *name_or_rule);
const char *zoneName(size_t i);           // the known names in turn, then nullptr
const char *zoneRule(const char *name);  // nullptr if not a known name

const char *lastError();

}  // namespace time_sync
