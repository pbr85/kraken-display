// m12 — CH422G IO expander bring-up.
//
// Goals, in order of how much they matter:
//
//  1. Prove the driver drives the right pins. Most of the expander's lines are
//     invisible to software, but EXIO1 is not: it is the GT911's reset, and
//     the GT911 is on the I2C bus. Holding EXIO1 low must make the touch
//     controller vanish from the bus, and releasing it must bring it back.
//     That is a definitive test of the bit mapping, not an inference.
//
//  2. Measure the cost of the global direction flip — the second of the four
//     Phase-0 questions SPEC.md left for hardware. IO_OE is not per-pin, so
//     reading the isolated inputs tri-states CTP_RST, DISP, LCD_RST and SD_CS
//     for the duration. This measures how long that window is and whether the
//     GT911 notices, both during and after.
//
//  3. Settle, or fail honestly, where A_SCAN and OD_EN live in the mode
//     register. The datasheet and the two vendor drivers disagree.
//
//  4. Blink the backlight, which needs a human to confirm — EXIO2 has no
//     software-visible effect.

#include <Arduino.h>
#include <esp_log.h>
#include <esp_system.h>

#include "board_pins.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"

namespace {

bool g_ok = true;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

// Same trick as m11: a power-on boot's report is overwritten by the USB reset
// the host provokes on enumeration, so stash it where a reset cannot reach.
constexpr uint32_t COLD_MAGIC = 0xC01DB012;
RTC_NOINIT_ATTR uint32_t g_cold_magic;
RTC_NOINIT_ATTR uint8_t g_cold_acked;
RTC_NOINIT_ATTR uint8_t g_cold_io;

bool touchPresent() { return i2c_bus::probeWrite(board::I2C_ADDR_TOUCH); }

// Bring the GT911 back after its reset line has been pulled low. The address
// is latched from INT at the moment reset is released, so this is not just
// "set the pin high again".
void releaseTouchReset() {
  pinMode(board::PIN_TOUCH_INT, OUTPUT);
  digitalWrite(board::PIN_TOUCH_INT, LOW);
  delay(10);
  ch422g::setIoBit(board::EXIO_TOUCH_RST, true);
  delay(200);
  pinMode(board::PIN_TOUCH_INT, INPUT);
  delay(50);
}

// --- 1. EXIO1 really is the touch reset -------------------------------------
void proveTouchResetMapping() {
  Serial.println();
  Serial.println("-- EXIO1 mapping: does it actually reset the GT911? --");

  releaseTouchReset();
  const bool before = touchPresent();
  Serial.printf("  CTP_RST high : GT911 at 0x5d %s\n",
                before ? "present" : "ABSENT");
  if (!before) {
    fail("GT911 not on the bus even with CTP_RST released");
    return;
  }

  if (!ch422g::setIoBit(board::EXIO_TOUCH_RST, false)) {
    fail("could not drive EXIO1 low");
    return;
  }
  delay(50);
  const bool during = touchPresent();
  Serial.printf("  CTP_RST low  : GT911 at 0x5d %s\n",
                during ? "STILL PRESENT" : "absent");

  releaseTouchReset();
  const bool after = touchPresent();
  Serial.printf("  released     : GT911 at 0x5d %s\n",
                after ? "present" : "ABSENT");

  if (during) {
    fail("EXIO1 low did not silence the GT911 — mapping or drive is wrong");
  }
  if (!after) {
    fail("GT911 did not come back after the reset was released");
  }
  if (!during && after) {
    Serial.println("  => EXIO1 = CTP_RST confirmed on hardware");
  }
}

// --- 2. What the global direction flip costs --------------------------------
void measureDirectionFlip() {
  Serial.println();
  Serial.println("-- direction flip: reading DI0/DI1 tri-states everything --");

  constexpr int ROUNDS = 20;
  int touch_lost_during = 0;
  int touch_lost_after = 0;
  int read_failures = 0;
  uint32_t worst_us = 0;
  uint8_t last_pins = 0;

  for (int i = 0; i < ROUNDS; ++i) {
    // Hand-rolled flip rather than ch422g::readPins(), so the GT911 can be
    // probed *inside* the window as well as after it. Same lock discipline.
    i2c_bus::Lock guard;
    if (!guard.ok()) {
      fail("could not take the I2C lock");
      return;
    }
    const uint32_t started = micros();
    if (!ch422g::setOutputsEnabled(false)) {
      fail("could not clear IO_OE");
      return;
    }
    delay(1);
    uint8_t pins = 0;
    if (!i2c_bus::probeRead(board::I2C_ADDR_CH422G_RD, &pins)) {
      ++read_failures;
    }
    if (!touchPresent()) {
      ++touch_lost_during;
    }
    const bool a = ch422g::setOutputsEnabled(true);
    const bool b = ch422g::writeIo(ch422g::ioShadow());
    const uint32_t elapsed = micros() - started;
    if (!a || !b) {
      fail("could not restore the expander after the flip");
      return;
    }
    if (elapsed > worst_us) {
      worst_us = elapsed;
    }
    last_pins = pins;
    if (!touchPresent()) {
      ++touch_lost_after;
    }
  }

  Serial.printf("  %d rounds, worst window %lu us\n", ROUNDS,
                static_cast<unsigned long>(worst_us));
  Serial.printf("  pin read failures            : %d\n", read_failures);
  Serial.printf("  GT911 unreachable *during*   : %d/%d\n", touch_lost_during,
                ROUNDS);
  Serial.printf("  GT911 unreachable *after*    : %d/%d\n", touch_lost_after,
                ROUNDS);
  Serial.printf("  last pin read 0x%02x -> DI0=%d DI1=%d\n", last_pins,
                (last_pins >> board::EXIO_DI0) & 1,
                (last_pins >> board::EXIO_DI1) & 1);

  if (read_failures != 0) {
    fail("the expander did not return pin state on every flip");
  }
  if (touch_lost_after != 0) {
    fail("the GT911 did not survive the direction flip");
  }
  // The isolated inputs are open with nothing wired to the terminal block, so
  // their optocouplers are off and the 4.7K pull-ups should read both high.
  const bool di0 = (last_pins >> board::EXIO_DI0) & 1;
  const bool di1 = (last_pins >> board::EXIO_DI1) & 1;
  if (!di0 || !di1) {
    Serial.println("  note: an isolated input reads low — either something is "
                   "wired to DIN0/DIN1, or the pin is being held down");
  }

  // Also exercise the driver's own call, so the shipped path is tested too.
  uint8_t via_driver = 0;
  if (!ch422g::readPins(&via_driver)) {
    fail("ch422g::readPins() failed");
  } else {
    Serial.printf("  ch422g::readPins() -> 0x%02x in %lu us\n", via_driver,
                  static_cast<unsigned long>(ch422g::lastFlipMicros()));
  }
}

// --- 3. Where do A_SCAN and OD_EN actually live? ----------------------------
//
// The datasheet's bit string is [SLEEP]00[OD_EN]0[A_SCAN]0[IO_OE], and its own
// worked examples agree with it (0x11 = "IO out, OC open-drain", 0x05 =
// "enable scan"). Both vendor drivers instead use A_SCAN=0x02, OD_EN=0x04.
//
// A_SCAN switching the chip to LED-scan mode should change what the read
// command returns, since the IO pins stop reflecting the output register. So
// set each candidate bit in turn and see which one disturbs the readback.
// Everything is restored immediately; nothing on this board depends on the
// expander while this runs.
void probeModeBits() {
  Serial.println();
  Serial.println("-- mode register: locating A_SCAN (datasheet 0x04 vs "
                 "drivers 0x02) --");

  const uint8_t marker = 0x1A;
  uint8_t baseline = 0;
  ch422g::writeIo(marker);
  if (!i2c_bus::probeRead(board::I2C_ADDR_CH422G_RD, &baseline)) {
    fail("no readback with IO_OE alone");
    return;
  }
  Serial.printf("  IO_OE only        (0x01): readback 0x%02x\n", baseline);

  for (uint8_t candidate : {static_cast<uint8_t>(0x02),
                            static_cast<uint8_t>(0x04)}) {
    uint8_t got = 0;
    i2c_bus::writeByte(board::I2C_ADDR_CH422G_SET,
                       static_cast<uint8_t>(ch422g::MODE_IO_OE | candidate));
    i2c_bus::writeByte(board::I2C_ADDR_CH422G_IO, marker);
    delay(2);
    const bool acked = i2c_bus::probeRead(board::I2C_ADDR_CH422G_RD, &got);
    // Restore before printing, so a surprise never lingers.
    i2c_bus::writeByte(board::I2C_ADDR_CH422G_SET, ch422g::MODE_IO_OE);
    i2c_bus::writeByte(board::I2C_ADDR_CH422G_IO, marker);
    Serial.printf("  IO_OE | 0x%02x      : readback %s0x%02x%s\n", candidate,
                  acked ? "" : "(no ack) ", got,
                  (acked && got != baseline) ? "   <- changed" : "");
  }
  Serial.println("  (a changed readback identifies A_SCAN; if neither moves "
                 "the test is inconclusive and the bits stay unexposed)");

  ch422g::begin();
}

// --- 4. Backlight, which only a human can confirm ---------------------------
void blinkBacklight() {
  Serial.println();
  Serial.println("-- EXIO2 = DISP/backlight: blinking 6 times, watch the "
                 "screen --");
  for (int i = 0; i < 6; ++i) {
    const bool on = (i % 2) == 0;
    ch422g::setIoBit(board::EXIO_DISP, on);
    Serial.printf("  backlight %s\n", on ? "ON " : "off");
    delay(800);
  }
  ch422g::setIoBit(board::EXIO_DISP, false);
  Serial.println("  left off");
}

void run() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m12 CH422G ===");

  if (!i2c_bus::begin()) {
    fail("i2c_bus::begin() failed");
    return;
  }

  uint8_t as_found = 0;
  const bool acked = i2c_bus::probeRead(board::I2C_ADDR_CH422G_RD, &as_found);
  const bool cold = esp_reset_reason() == ESP_RST_POWERON;
  Serial.printf("reset    : %s\n", cold ? "power-on" : "warm");
  Serial.printf("IO as found: %s0x%02x\n", acked ? "" : "(no ack) ", as_found);
  if (cold) {
    g_cold_acked = acked ? 1 : 0;
    g_cold_io = as_found;
    g_cold_magic = COLD_MAGIC;
  }
  if (g_cold_magic == COLD_MAGIC) {
    Serial.printf("IO at last true power-on: %s0x%02x  <- the expander's real "
                  "reset defaults\n",
                  g_cold_acked ? "" : "(no ack) ", g_cold_io);
  } else {
    Serial.println("IO at last true power-on: not captured yet");
  }

  if (!ch422g::begin()) {
    fail("ch422g::begin() failed");
    return;
  }
  Serial.printf("after begin(): mode 0x%02x, io 0x%02x, oc 0x%02x\n",
                ch422g::modeShadow(), ch422g::ioShadow(), ch422g::ocShadow());

  proveTouchResetMapping();
  measureDirectionFlip();
  probeModeBits();

  // The isolated outputs go through optocouplers to the terminal block, so
  // there is nothing to observe without external wiring. Exercise the path and
  // say plainly that it is unverified.
  if (!ch422g::setOcBit(board::EXOC_DO0, true) ||
      !ch422g::setOcBit(board::EXOC_DO1, true) || !ch422g::writeOc(0x00)) {
    fail("OC writes were not ACKed");
  } else {
    Serial.println();
    Serial.println("-- OC0/OC1 (DO0/DO1) written and cleared; ACK only. "
                   "Confirming they switch needs DOUT0/DOUT1 wired back to "
                   "DIN0/DIN1 on the terminal block — deferred to m19. --");
  }

  blinkBacklight();

  Serial.println();
  Serial.println(g_ok ? "RESULT: PASS (backlight blink needs a human)"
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
  // Muted for the same reason as m11: probing absent addresses is normal here
  // and the Arduino I2C layer logs every NACK at ERROR level.
  esp_log_level_set("*", ESP_LOG_NONE);
  run();
}

void loop() { delay(5000); }
