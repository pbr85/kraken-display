// microSD over SPI.
//
// Two things about this board make it unlike a normal Arduino SD setup:
//
//  1. **Chip select is not a GPIO.** It is CH422G EXIO4, reachable only over
//     I2C, so it cannot be toggled per transaction at any sensible speed. The
//     card is the only device on this SPI bus, so the driver does what the
//     vendor does: assert CS once at mount and leave it asserted. The SPI
//     driver is told `gpio_cs = -1` so it never tries to drive one.
//
//     The consequence is in ioexp_ch422g: clearing IO_OE to read the isolated
//     inputs floats EXIO4 high, i.e. **deasserts the card mid-transaction**.
//     Never let a readPins() interleave with card I/O.
//
//  2. **There is no card-detect signal.** The socket's CD pin is tied to GND
//     on the schematic, so insertion and removal are invisible; the only way
//     to discover a missing card is a failed transaction.
//
// SPI is 1-bit only — the socket's D1 and D2 are unconnected, so the 4-bit
// SDIO mode the ESP32-S3 could otherwise do is not wired.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace sdcard {

struct Info {
  char name[8];
  uint64_t capacity_bytes;
  uint32_t speed_khz;
  uint16_t block_size;
  bool is_sdhc;
};

// Asserts CS through the expander and mounts FAT at /sd. Returns false if no
// card answers — which, with no card-detect line, is the only way to find out.
bool begin(int max_freq_khz = 20000);
void end();

bool mounted();
const Info &info();

// Writes `bytes` of a repeating pattern, then reads it back and compares.
// Returns false on any mismatch. Throughput is reported through the two
// out-parameters, in KB/s.
bool selfTest(size_t bytes, float *write_kbs, float *read_kbs);

// Why the last begin() or selfTest() failed, including errno where the VFS
// reported one. "Mismatch or error" on its own is not a diagnosis.
const char *lastError();

}  // namespace sdcard
