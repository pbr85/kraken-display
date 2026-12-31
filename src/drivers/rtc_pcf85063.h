// PCF85063A real-time clock, I2C address 0x51 on the shared bus.
//
// This part was not in the component list this project started from — it was
// found on the schematic during Phase 0. It has a 32.768 kHz crystal and its
// VDD is Schottky-OR'd from 3V3 and the Li cell (D15/D16), so it is meant to
// keep time across a power cut whenever a battery is fitted.
//
// Its INT output goes to GPIO6. Nothing here uses it yet; alarms and the
// countdown timer are left alone.
//
// One thing the vendor driver omits and this one does not: the **OS flag**,
// bit 7 of the seconds register. It is set when the oscillator has stopped,
// which is exactly what happens across a power loss with no backup. Without
// checking it you cannot tell a valid time from a garbage one, and the clock
// will happily report nonsense with no error.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace rtc {

struct DateTime {
  uint16_t year;   // full year; the chip stores 00-99, see YEAR_BASE
  uint8_t month;   // 1-12
  uint8_t day;     // 1-31
  uint8_t weekday; // 0-6, 0 = Sunday
  uint8_t hour;    // 0-23, the driver keeps the chip in 24-hour mode
  uint8_t minute;
  uint8_t second;
};

// The chip holds two year digits and takes no view on the century. The vendor
// driver maps them onto 1970+; this one uses 2000+, which is the only choice
// that makes the clock's own date arithmetic land in this century.
constexpr uint16_t YEAR_BASE = 2000;

// Verifies the chip answers, takes it out of STOP if it was stopped, and
// forces 24-hour mode. Does not clear the OS flag — that is a decision for
// the caller, because clearing it discards the only evidence that the time
// was ever lost.
bool begin();

// True when the oscillator has stopped since the time was last set, i.e. the
// time read back is not trustworthy.
bool oscillatorStopped();

bool read(DateTime *out);
// Writes the time and, as a side effect, clears the OS flag — the chip does
// that itself when the seconds register is written.
bool write(const DateTime &dt);

// One byte of battery-backed RAM at register 0x03. Survives whatever the
// clock survives, which makes it a convenient marker for "this board has kept
// power (or a cell) since the last run".
bool readRam(uint8_t *out);
bool writeRam(uint8_t value);

// Formats as "YYYY-MM-DD HH:MM:SS" into a caller-supplied buffer of at least
// 20 bytes. Returns the buffer.
const char *format(const DateTime &dt, char *buf, size_t len);

}  // namespace rtc
