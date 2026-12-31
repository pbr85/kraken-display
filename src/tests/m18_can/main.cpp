// m18 — CAN (TWAI) bring-up, standalone.
//
// A lone CAN node is normally untestable, because a transmitter needs another
// node to acknowledge every frame. TWAI's no-acknowledgement mode removes that
// requirement, and self-reception hands the frame back to us, so one board can
// exercise the whole path: controller TX, the TJA1051 driver, the wire, the
// receiver, and controller RX.
//
// Two things this does NOT prove, and the test says so rather than implying
// otherwise:
//   - Interoperability with a real peer. Nothing here checks that another
//     node would accept our timing.
//   - Termination. R61 is switched out by default, so the bus is unterminated;
//     that is survivable over a few centimetres of PCB and says nothing about
//     a real cable run.
//
// The negative control at the end is the interesting part: switching to normal
// mode with no peer must FAIL, because there is nobody to acknowledge. If it
// were to succeed, the frames would not be reaching the wire at all and the
// self-test above would have been proving nothing.

#include <Arduino.h>
#include <esp_log.h>

#include "board_pins.h"
#include "drivers/can_twai.h"

namespace {

bool g_ok = true;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

void printStats(const char *label) {
  const can::Stats s = can::stats();
  Serial.printf("  %-14s state=%s tx_err=%lu rx_err=%lu tx_failed=%lu "
                "bus_err=%lu arb_lost=%lu\n",
                label, s.state, static_cast<unsigned long>(s.tx_error_counter),
                static_cast<unsigned long>(s.rx_error_counter),
                static_cast<unsigned long>(s.tx_failed),
                static_cast<unsigned long>(s.bus_error),
                static_cast<unsigned long>(s.arb_lost));
}

// Sends `count` frames with varying id/length/payload and requires every one
// back, byte for byte.
bool loopbackAt(uint32_t kbps, int count) {
  if (!can::begin(kbps, true)) {
    Serial.printf("  %4lu kbit/s  driver install FAILED\n",
                  static_cast<unsigned long>(kbps));
    return false;
  }

  int sent = 0, got = 0, mismatched = 0;
  for (int i = 0; i < count; ++i) {
    can::Frame tx = {};
    tx.id = 0x100 + i;
    tx.extended = (i % 4) == 3;  // exercise 29-bit ids too
    if (tx.extended) {
      tx.id = 0x12340000u + i;
    }
    tx.len = static_cast<uint8_t>(i % 9);
    for (uint8_t b = 0; b < tx.len; ++b) {
      tx.data[b] = static_cast<uint8_t>(i * 17 + b);
    }
    if (!can::transmit(tx, 200)) {
      continue;
    }
    ++sent;

    can::Frame rx = {};
    if (!can::receive(&rx, 200)) {
      continue;
    }
    ++got;
    bool same = rx.id == tx.id && rx.len == tx.len && rx.extended == tx.extended;
    for (uint8_t b = 0; same && b < tx.len; ++b) {
      same = rx.data[b] == tx.data[b];
    }
    if (!same) {
      ++mismatched;
    }
  }

  Serial.printf("  %4lu kbit/s  sent %d/%d, received %d, mismatched %d\n",
                static_cast<unsigned long>(kbps), sent, count, got, mismatched);
  const bool ok = sent == count && got == count && mismatched == 0;
  if (!ok) {
    printStats("stats");
  }
  can::end();
  return ok;
}

void run() {
  g_ok = true;
  Serial.println();
  Serial.println("=== waveshare_touch43b — m18 CAN (TWAI) ===");
  Serial.printf("pins     : TX=%d RX=%d, TJA1051T/3 (VIO=3V3, S strapped to "
                "GND so always in normal mode)\n",
                board::PIN_CAN_TX, board::PIN_CAN_RX);
  Serial.println("note     : SW2 leaves the 120R termination OFF by default, so");
  Serial.println("           the bus is unterminated for this test.");

  Serial.println();
  Serial.println("-- self-reception loopback, no-ACK mode --");
  static const uint32_t RATES[] = {125, 250, 500, 1000};
  int rates_ok = 0;
  for (unsigned i = 0; i < sizeof(RATES) / sizeof(RATES[0]); ++i) {
    if (loopbackAt(RATES[i], 12)) {
      ++rates_ok;
    } else {
      fail("loopback did not come back clean at this bit rate");
    }
  }
  Serial.printf("  => %d of %u bit rates clean\n", rates_ok,
                static_cast<unsigned>(sizeof(RATES) / sizeof(RATES[0])));

  // --- negative control ----------------------------------------------------
  Serial.println();
  Serial.println("-- negative control: normal mode with no peer --");
  Serial.println("   This MUST fail. Nobody is on the bus to acknowledge, so a");
  Serial.println("   success would mean the frames never reached the wire and");
  Serial.println("   the loopback above proved nothing.");
  if (!can::begin(500, false)) {
    fail("could not install the driver in normal mode");
  } else {
    can::Frame tx = {};
    tx.id = 0x7FF;
    tx.len = 1;
    tx.data[0] = 0x5A;
    // Queuing succeeds; the failure shows up as the controller retrying and
    // its transmit error counter climbing, so give it a moment and look there.
    can::transmit(tx, 100);
    delay(300);
    const can::Stats s = can::stats();
    printStats("after 1 frame");
    if (s.tx_error_counter == 0 && s.tx_failed == 0 && s.bus_error == 0) {
      fail("transmitting to nobody reported no error at all — the frames are "
           "probably not reaching the transceiver");
    } else {
      Serial.println("  => errors as expected: the frames really are going out");
      Serial.println("     on the wire and nobody is answering.");
    }
    if (can::recoverFromBusOff()) {
      Serial.println("  (controller had gone bus-off; recovery started)");
      delay(200);
    }
    can::end();
  }

  Serial.println();
  Serial.println(g_ok ? "RESULT: PASS" : "RESULT: FAIL — see above");
  Serial.println("(interoperability with a real peer is NOT covered by this)");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  delay(200);
  esp_log_level_set("*", ESP_LOG_NONE);
  run();
}

void loop() {
  delay(15000);
  run();
}
