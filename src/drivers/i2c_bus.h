// Shared I2C bus for the ESP32-S3-Touch-LCD-4.3B.
//
// One physical bus carries four devices: the CH422G IO expander, the GT911
// touch controller, the PCF85063A RTC, and whatever the user hangs off the
// level-shifted external header. Display bring-up, touch polling and the RTC
// all want it from different tasks, so every transaction is mutex-guarded
// from day one — the sibling project learned that the expensive way.
//
// The convenience wrappers each take the lock themselves. Use Lock directly
// only when a sequence of transactions must not be interleaved (the CH422G's
// direction flip, for instance, is a write-read-write that must stay atomic).

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace i2c_bus {

// Idempotent. Returns false if the bus could not be brought up at all.
bool begin();

// RAII guard. Construct, check ok(), do the transactions, let it fall out of
// scope. A timeout that expires leaves ok() false and takes no lock.
class Lock {
 public:
  explicit Lock(uint32_t timeout_ms = 1000);
  ~Lock();
  Lock(const Lock &) = delete;
  Lock &operator=(const Lock &) = delete;
  bool ok() const { return held_; }

 private:
  bool held_;
};

// Address-only write probe: START, address+W, look for ACK, STOP. This is the
// classic scan primitive, but note it says nothing about read-only addresses —
// the CH422G's read command lives at a different address than its writes.
bool probeWrite(uint8_t addr);

// One-byte read probe: START, address+R, look for ACK. Needed to see the
// CH422G's read-IO address, which never ACKs a write.
bool probeRead(uint8_t addr, uint8_t *out = nullptr);

bool write(uint8_t addr, const uint8_t *data, size_t len);
bool writeByte(uint8_t addr, uint8_t value);
bool read(uint8_t addr, uint8_t *data, size_t len);

// Write then read under a repeated start, without releasing the bus in
// between. Devices with multi-byte register addresses need this — the GT911
// takes a 16-bit big-endian address and would see a plain stop-then-start as
// two unrelated transactions.
bool writeRead(uint8_t addr, const uint8_t *wr, size_t wlen, uint8_t *rd,
               size_t rlen);

}  // namespace i2c_bus
