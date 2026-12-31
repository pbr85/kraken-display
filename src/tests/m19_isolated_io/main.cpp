// m19 — isolated digital IO, with DOUT0→DIN0 and DOUT1→DIN1 wired on the
// terminal block.
//
// Both directions run through the CH422G: the outputs are OC0/OC1 driving
// optocouplers, the inputs are EXIO0/EXIO5 read back through the expander's
// global direction flip. So this milestone also exercises the awkward part of
// ioexp_ch422g in its intended use for the first time.
//
// The polarity is measured rather than assumed. The output side drives an
// optocoupler LED through a series resistor and the input side has a 4.7K
// pull-up, so which way round "asserted" appears at the expander is a
// question about the board, not about the code. The test sweeps all four
// output combinations and prints the truth table it finds; SPEC records
// whatever comes back.
//
// It also checks the two channels are independent. A single jumper, or a
// short between the two, would still produce a table that "responds" — but
// not one where each input follows only its own output.

#include <Arduino.h>
#include <esp_log.h>

#include "board_pins.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"

namespace {

bool g_ok = true;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

struct Row {
  bool do0;
  bool do1;
  bool read_ok;
  uint8_t pins;
  bool di0;
  bool di1;
};

Row measure(bool do0, bool do1) {
  Row r = {};
  r.do0 = do0;
  r.do1 = do1;
  uint8_t oc = 0;
  if (do0) oc |= (1u << board::EXOC_DO0);
  if (do1) oc |= (1u << board::EXOC_DO1);
  ch422g::writeOc(oc);
  // Optocouplers are slow compared with everything else here; give both the
  // LED and the phototransistor time to settle before believing the input.
  delay(20);
  r.read_ok = ch422g::readPins(&r.pins);
  r.di0 = (r.pins >> board::EXIO_DI0) & 1;
  r.di1 = (r.pins >> board::EXIO_DI1) & 1;
  return r;
}

void run() {
  g_ok = true;
  Serial.println();
  Serial.println("=== waveshare_touch43b — m19 isolated DI/DO ===");
  Serial.println("wiring   : expects DOUT0->DIN0 and DOUT1->DIN1 bridged on");
  Serial.println("           the 3.5 mm terminal block (P1 pins 11->15, 12->16)");
  Serial.printf("mapping  : DO0=OC%u DO1=OC%u, DI0=EXIO%u DI1=EXIO%u\n",
                board::EXOC_DO0, board::EXOC_DO1, board::EXIO_DI0,
                board::EXIO_DI1);

  if (!i2c_bus::begin() || !ch422g::begin()) {
    fail("expander bring-up failed");
    return;
  }

  Serial.println();
  Serial.println("-- truth table (polarity measured, not assumed) --");
  Serial.println("   DO0 DO1 | raw  DI0 DI1");
  Row rows[4];
  int idx = 0;
  for (int a = 0; a < 2; ++a) {
    for (int b = 0; b < 2; ++b) {
      Row r = measure(a != 0, b != 0);
      rows[idx++] = r;
      Serial.printf("    %d   %d  | 0x%02x  %d   %d%s\n", r.do0 ? 1 : 0,
                    r.do1 ? 1 : 0, r.pins, r.di0 ? 1 : 0, r.di1 ? 1 : 0,
                    r.read_ok ? "" : "   (READ FAILED)");
      if (!r.read_ok) {
        fail("could not read the expander pins");
      }
    }
  }
  ch422g::writeOc(0);

  // rows[] is indexed by (do0 << 1) | do1.
  const Row &off = rows[0];  // 0,0
  const Row &d1 = rows[1];   // 0,1
  const Row &d0 = rows[2];   // 1,0
  const Row &both = rows[3]; // 1,1

  Serial.println();
  Serial.println("-- interpretation --");

  const bool di0_responds = d0.di0 != off.di0;
  const bool di1_responds = d1.di1 != off.di1;

  if (!di0_responds && !di1_responds) {
    Serial.println("  Neither input moved when its output was driven.");
    Serial.println("  Either the bridges are not fitted, or the isolated loop");
    Serial.println("  has no current path. Check P1 11->15 and 12->16.");
    fail("no response on either channel");
    return;
  }
  if (!di0_responds) {
    fail("DI0 did not respond to DO0 — check the DOUT0->DIN0 bridge");
  }
  if (!di1_responds) {
    fail("DI1 did not respond to DO1 — check the DOUT1->DIN1 bridge");
  }

  if (di0_responds && di1_responds) {
    // Asserting the output drove the input to this level:
    const bool active_level_0 = d0.di0;
    const bool active_level_1 = d1.di1;
    Serial.printf("  DO0 asserted drives DI0 to %d (idle %d)\n",
                  active_level_0 ? 1 : 0, off.di0 ? 1 : 0);
    Serial.printf("  DO1 asserted drives DI1 to %d (idle %d)\n",
                  active_level_1 ? 1 : 0, off.di1 ? 1 : 0);
    if (active_level_0 == active_level_1) {
      Serial.printf("  => both channels are ACTIVE %s at the expander\n",
                    active_level_0 ? "HIGH" : "LOW");
    } else {
      fail("the two channels have opposite polarity, which no sane wiring "
           "explains — suspect a mis-set bridge");
    }

    // Independence: driving one output must not move the other input.
    const bool cross_0 = d1.di0 != off.di0;  // DO1 disturbed DI0
    const bool cross_1 = d0.di1 != off.di1;  // DO0 disturbed DI1
    if (cross_0 || cross_1) {
      Serial.printf("  cross-coupling: DO1->DI0 %s, DO0->DI1 %s\n",
                    cross_0 ? "YES" : "no", cross_1 ? "YES" : "no");
      fail("the two channels are not independent — the bridges may be crossed "
           "or shorted");
    } else {
      Serial.println("  => channels are independent: each input follows only");
      Serial.println("     its own output");
    }

    // And with both asserted, both inputs must show the active level.
    if (both.di0 != active_level_0 || both.di1 != active_level_1) {
      fail("driving both outputs together did not assert both inputs");
    } else {
      Serial.println("  => both channels work simultaneously");
    }
  }

  Serial.println();
  Serial.println("-- note on cost --");
  Serial.printf("  Each input read costs a global direction flip, last one "
                "%lu us,\n",
                static_cast<unsigned long>(ch422g::lastFlipMicros()));
  Serial.println("  during which SD_CS is released. m16 showed one such flip");
  Serial.println("  is enough to break a card transfer, so DI polling and SD");
  Serial.println("  I/O must never overlap.");

  Serial.println();
  Serial.println(g_ok ? "RESULT: PASS" : "RESULT: FAIL — see above");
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
