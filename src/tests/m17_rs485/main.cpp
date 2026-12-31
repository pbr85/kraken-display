// m17 — RS485, as far as a single board can go.
//
// Most of this milestone needs a second node, so the test is built around what
// one board can actually establish, and says plainly what it cannot.
//
// What it CAN do: test my reading of the direction circuit. RE is tied to DE,
// so the receiver should be disabled while transmitting and the board should
// never hear itself. That is a falsifiable prediction — if bytes come back, my
// reading of the schematic is wrong and SPEC needs correcting.
//
// What it CANNOT do:
//
//  - Measure the RO output level. The SP3485EN runs from 5 V, so its RO pin
//    swings to roughly 5 V and drives GPIO43 directly (R64 is a 4.7K pull-up
//    to 3V3, not a series limiter). That is above the ESP32-S3's 3.6 V
//    absolute maximum on paper, and it is the last open question from Phase 0.
//    A GPIO read returns "high" whether the line sits at 3.3 V or 5 V, and
//    GPIO43 has no ADC. **This needs a meter or a scope — no firmware can
//    answer it.**
//
//  - Prove the bus works. Framing, timing and interoperability all need a
//    peer. The USB-to-RS485 converter in the board's box would do.

#include <Arduino.h>
#include <esp_log.h>

#include "board_pins.h"
#include "drivers/rs485.h"

namespace {

bool g_ok = true;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

void run() {
  g_ok = true;
  Serial.println();
  Serial.println("=== waveshare_touch43b — m17 RS485 ===");
  Serial.printf("pins     : TX=%d RX=%d (the module's UART0 pads), UART1 via "
                "the GPIO matrix\n",
                board::PIN_RS485_TX, board::PIN_RS485_RX);
  Serial.println("wiring   : SP3485EN, DI tied to GND, DE+RE driven from TX");
  Serial.println("           through S1. No direction line exists in firmware.");

  // --- 1. resting level ----------------------------------------------------
  rs485::end();
  const int idle = rs485::rawRxLevel();
  Serial.println();
  Serial.println("-- resting state of RO --");
  Serial.printf("  RX pin reads %s at idle\n", idle ? "HIGH" : "LOW");
  if (!idle) {
    fail("RO is low at idle — the bus bias network or the receiver is not "
         "doing its job");
  } else {
    Serial.println("  => expected: TX idles high, so S1 holds DE/RE low, the");
    Serial.println("     receiver is enabled, and the idle bus reads as a 1.");
  }

  // --- 2. is the receiver really disabled while transmitting? --------------
  //
  // Hold TX low by hand. That turns S1 off, DE/RE go high, the driver puts a
  // dominant 0 on the bus — and if RE really is tied to DE, the receiver is
  // off and RO is left to the 4.7K pull-up, so the pin should stay HIGH. If it
  // goes LOW we are hearing our own dominant bit, which would mean the
  // receiver stays enabled and the schematic reading in SPEC is wrong.
  Serial.println();
  Serial.println("-- receiver during transmit (tests the SPEC reading) --");
  pinMode(board::PIN_RS485_TX, OUTPUT);
  digitalWrite(board::PIN_RS485_TX, LOW);
  delay(5);
  const int during = rs485::rawRxLevel();
  digitalWrite(board::PIN_RS485_TX, HIGH);
  delay(5);
  pinMode(board::PIN_RS485_TX, INPUT);
  Serial.printf("  TX driven LOW (driver enabled, bus dominant): RX reads %s\n",
                during ? "HIGH" : "LOW");
  if (during) {
    Serial.println("  => matches SPEC: RE is tied to DE, so the receiver is");
    Serial.println("     disabled while transmitting and there is no echo.");
  } else {
    Serial.println("  => CONTRADICTS SPEC: the board hears its own dominant");
    Serial.println("     bit, so the receiver stays enabled during transmit.");
    fail("the direction circuit does not behave as SPEC describes");
  }

  // --- 3. no local echo over the UART -------------------------------------
  Serial.println();
  Serial.println("-- UART transmit, and whether anything comes back --");
  if (!rs485::begin(115200)) {
    fail("rs485::begin() failed");
    return;
  }
  static const uint8_t probe[] = "M17-RS485-PROBE\r\n";
  const size_t sent = rs485::write(probe, sizeof(probe) - 1);
  rs485::flush();
  delay(50);
  uint8_t back[64];
  const size_t got = rs485::read(back, sizeof(back));
  Serial.printf("  sent %u bytes at 115200 8N1, received %u\n",
                static_cast<unsigned>(sent), static_cast<unsigned>(got));
  if (got == 0) {
    Serial.println("  => no echo, as predicted for a lone node with RE tied to");
    Serial.println("     DE. Not evidence the bus works — only that it is");
    Serial.println("     wired the way SPEC says.");
  } else {
    Serial.printf("  => %u bytes came back. Either a peer answered, or the\n",
                  static_cast<unsigned>(got));
    Serial.println("     receiver is not disabled during transmit.");
    for (size_t i = 0; i < got && i < 32; ++i) {
      Serial.printf("%02x ", back[i]);
    }
    Serial.println();
  }

  // --- what is still blocked ----------------------------------------------
  Serial.println();
  Serial.println("-- still open, and not answerable in firmware --");
  Serial.println("  The SP3485EN runs from 5 V, so RO swings to ~5 V into");
  Serial.println("  GPIO43, above the ESP32-S3's 3.6 V absolute maximum. A");
  Serial.println("  GPIO read says HIGH at 3.3 V and at 5 V alike, and GPIO43");
  Serial.println("  has no ADC. Measure RO (U7 pin 1) with a meter.");
  Serial.println("  A real bus test needs a peer — the USB-RS485 converter");
  Serial.println("  from the board's box is enough.");

  Serial.println();
  Serial.println(g_ok ? "RESULT: PASS (for what one board can check)"
                      : "RESULT: FAIL — see above");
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
