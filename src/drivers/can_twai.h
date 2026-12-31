// CAN via the ESP32-S3 TWAI controller and a TJA1051T/3 transceiver.
//
// Board facts that shape this driver (all from the schematic, Phase 0):
//
//  - TX = GPIO15, RX = GPIO16.
//  - The transceiver is the **/3 variant**: VCC is 5 V but VIO is a separate
//    3V3 supply, so its logic pins are 3.3 V native. No level shifting, and
//    nothing over-voltage on the MCU.
//  - Its silent/standby pin S is strapped to GND through R96, so the
//    transceiver is **permanently in normal mode**. There is no software
//    standby, and no way to electrically detach from the bus.
//  - The 120 Ω termination (R61) is switched in by SW2 and is OFF by default.
//
// Because the transceiver cannot be silenced, a "loopback" here is not purely
// internal: frames really do go out on the wire. Self-test mode simply stops
// the controller from requiring an acknowledgement from another node.

#pragma once

#include <stdint.h>

namespace can {

struct Frame {
  uint32_t id;
  uint8_t data[8];
  uint8_t len;
  bool extended;
  bool rtr;
};

struct Stats {
  uint32_t msgs_to_tx;
  uint32_t msgs_to_rx;
  uint32_t tx_failed;
  uint32_t rx_missed;
  uint32_t arb_lost;
  uint32_t bus_error;
  uint32_t tx_error_counter;
  uint32_t rx_error_counter;
  const char *state;  // "running", "bus-off", ...
};

// bitrate_kbps must be one of 25, 50, 100, 125, 250, 500, 800, 1000.
//
// self_test = true puts the controller in no-acknowledgement mode, which is
// what makes a single node useful: it transmits, receives its own frame, and
// does not treat the missing ACK from a non-existent peer as an error.
bool begin(uint32_t bitrate_kbps, bool self_test);
void end();

bool transmit(const Frame &f, uint32_t timeout_ms = 100);
bool receive(Frame *out, uint32_t timeout_ms = 100);

Stats stats();
// Returns false if the controller is not in the bus-off state, or if recovery
// could not be started.
bool recoverFromBusOff();

}  // namespace can
