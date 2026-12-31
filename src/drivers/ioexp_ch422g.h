// CH422G IO expander (U11) — the board's second most important driver.
//
// Six control lines are only reachable through this chip: the GT911 reset,
// the panel DISP/backlight enable, the panel reset, the SD chip select, and
// the two isolated digital inputs. Bring it up before display, touch or SD.
//
// Three things about this part shape the whole API:
//
//  1. It has no device address. The I2C address byte *is* the command, so
//     writes and reads go to four different addresses (see board_pins.h).
//     Nothing here is a register read-modify-write; every register except the
//     pin state is write-only, so the driver keeps shadows.
//
//  2. Output-enable is global. There is no per-pin direction. Reading the two
//     isolated inputs means clearing IO_OE, which tri-states all eight IO
//     pins — including the touch reset, the backlight enable, the panel reset
//     and the SD chip select. readPins() is therefore an explicit, deliberate
//     call with a documented cost, never a background poll.
//
//  3. It keeps its state across an MCU reset. It has its own supply and no
//     reset line, so after a reflash it is still holding whatever the last
//     firmware wrote. begin() establishes a known state rather than assuming
//     the power-on defaults.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ch422g {

// Mode-register bit. Only this one is trustworthy: the CH422G datasheet's bit
// string and its own worked examples put A_SCAN at 0x04 and OD_EN at 0x10,
// while both the Waveshare and the Espressif drivers use 0x02 and 0x04. All
// three agree that IO_OE is bit 0, and this board never needs the other two —
// so they are deliberately not exposed. Do not guess at them: on the
// datasheet's layout, writing 0x04 for "open drain" would instead enable
// A_SCAN and switch the chip out of IO-expander mode entirely.
constexpr uint8_t MODE_IO_OE = 0x01;

// Known-good starting state for this board:
//   EXIO0 (DI0)      low  — an input in hardware; driving it low never fights
//                            the optocoupler, whereas driving it high would
//   EXIO1 (CTP_RST)  high — touch out of reset
//   EXIO2 (DISP)     low  — backlight and panel off until the display driver
//   EXIO3 (LCD_RST)  high — panel out of reset
//   EXIO4 (SD_CS)    high — deasserted
//   EXIO5 (DI1)      low  — as EXIO0
constexpr uint8_t INITIAL_IO = 0x1A;

// Writes the known state above. Safe to call more than once.
bool begin(uint8_t initial_io = INITIAL_IO);

bool writeIo(uint8_t value);
bool setIoBit(uint8_t bit, bool level);
uint8_t ioShadow();

bool writeOc(uint8_t value);
bool setOcBit(uint8_t bit, bool level);
uint8_t ocShadow();

bool setOutputsEnabled(bool enabled);
uint8_t modeShadow();

// Reads the actual IO pin levels.
//
// COST: clears IO_OE for the duration, so for roughly a millisecond all eight
// IO pins stop being driven — CTP_RST, DISP/backlight, LCD_RST and SD_CS all
// float. The bus lock is held across the whole flip so nothing else can
// interleave, and the previous output state is restored before returning.
// Never call this from a periodic task while the display or an SD transfer is
// live. lastFlipMicros() reports how long the last window actually was.
bool readPins(uint8_t *out);
uint32_t lastFlipMicros();

}  // namespace ch422g
