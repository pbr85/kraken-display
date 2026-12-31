// m11 — I2C bus scan.
//
// Settles the first of the four Phase-0 questions SPEC.md left for hardware:
// what actually answers on the shared bus, and at which addresses.
//
// Two passes, because a single scan cannot answer it:
//
//   As-found   — straight after boot, nothing written. This is only a true
//                power-on reading if the board was actually power-cycled: the
//                CH422G has its own supply and no reset line, so it keeps its
//                output register across an MCU reset or a reflash. After a
//                soft reset it is still holding whatever the previous firmware
//                left, which includes CTP_RST high. The reset reason and the
//                as-found IO register are both reported so the two cases can
//                be told apart without guessing.
//
//   Warm pass  — after the documented CH422G + GT911 reset sequence, which is
//                what latches the touch controller's address. Confirms 0x5D
//                rather than 0x14.
//
// Each address is probed twice, with a write and with a read. That matters
// here: the CH422G has no device address, its command byte *is* the address,
// so its write commands (0x24/0x23/0x38) and its read command (0x26) live at
// different addresses — and the probe is what showed they are not actually
// direction-specific.
//
// The scan runs once at boot, but the interesting run is the one straight
// after a power cycle, whose output is printed before any host can attach.
// So the result is cached and reprinted from loop() until someone reads it.
//
// The CH422G writes below are raw on purpose — the real driver lands in m12.

#include <Arduino.h>
#include <esp_log.h>
#include <esp_system.h>

#include "board_pins.h"
#include "drivers/i2c_bus.h"

namespace {

constexpr uint8_t SCAN_FIRST = 0x08;
constexpr uint8_t SCAN_LAST = 0x77;

// One entry per 7-bit address; index is the address itself.
struct ScanResult {
  bool write_ack[128];
  bool read_ack[128];
};

struct Report {
  esp_reset_reason_t reset_reason;
  bool bus_ok;
  bool expander_acked;
  uint8_t expander_as_found;
  ScanResult cold;
  ScanResult warm;
  bool ok;
  const char *first_failure;
};

Report g_report;

// Catching a genuine power-on is harder than it looks. Plugging USB in powers
// the board (ESP_RST_POWERON), but the host's cdc_acm then asserts DTR/RTS,
// which the USB-Serial-JTAG peripheral turns into a chip reset — so by the
// time anyone can attach a terminal, esp_reset_reason() already says
// ESP_RST_USB and the power-on report has been overwritten by a warm one.
//
// RTC_NOINIT memory is exactly the right lifetime for this: it survives a
// reset but not a loss of power. So a power-on boot records its own answer
// here, and every warm boot afterwards can report it. A stale magic left over
// from a previous session is not a problem — a power-on boot overwrites it
// before anyone reads it.
constexpr uint32_t COLD_MAGIC = 0xC01DB007;
RTC_NOINIT_ATTR uint32_t g_cold_magic;
RTC_NOINIT_ATTR uint8_t g_cold_expander_acked;
RTC_NOINIT_ATTR uint8_t g_cold_expander_value;
RTC_NOINIT_ATTR uint8_t g_cold_touch_5d;
RTC_NOINIT_ATTR uint8_t g_cold_touch_14;

void fail(const char *what) {
  g_report.ok = false;
  if (g_report.first_failure == nullptr) {
    g_report.first_failure = what;
  }
}

const char *resetReasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external pin";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_USB: return "USB peripheral";
    case ESP_RST_JTAG: return "JTAG";
    case ESP_RST_BROWNOUT: return "brownout";
    default: return "other";
  }
}

void scan(ScanResult *out) {
  for (uint16_t a = 0; a < 128; ++a) {
    out->write_ack[a] = false;
    out->read_ack[a] = false;
  }
  for (uint8_t a = SCAN_FIRST; a <= SCAN_LAST; ++a) {
    out->write_ack[a] = i2c_bus::probeWrite(a);
    out->read_ack[a] = i2c_bus::probeRead(a);
  }
}

// i2cdetect-style grid. W = ACKed a write, R = ACKed a read, B = both.
void printGrid(const ScanResult &r) {
  Serial.println("     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f");
  for (uint8_t row = 0x00; row < 0x80; row += 0x10) {
    Serial.printf("%02x: ", row);
    for (uint8_t col = 0; col < 0x10; ++col) {
      const uint8_t a = row + col;
      if (a < SCAN_FIRST || a > SCAN_LAST) {
        Serial.print("   ");
        continue;
      }
      const char *cell = "-- ";
      if (r.write_ack[a] && r.read_ack[a]) {
        cell = "B  ";
      } else if (r.write_ack[a]) {
        cell = "W  ";
      } else if (r.read_ack[a]) {
        cell = "R  ";
      }
      Serial.print(cell);
    }
    Serial.println();
  }
}

uint8_t countAcks(const ScanResult &r, uint8_t first, uint8_t last) {
  uint8_t n = 0;
  for (uint8_t a = first; a <= last; ++a) {
    if (r.write_ack[a] || r.read_ack[a]) {
      ++n;
    }
  }
  return n;
}

// The vendor's reset sequence, verbatim from waveshare_rgb_lcd_port.c. The
// GT911 latches its I2C address from the INT level at the moment reset is
// released: INT low selects 0x5D, INT high selects 0x14. Getting the order
// wrong is the difference between a working touch panel and a silent bus.
void resetTouch() {
  // IO_OE = 1: enable the IO7..IO0 output drivers. They power up as inputs,
  // which is why nothing on the expander drives anything before this write.
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_SET, 0x01)) {
    fail("CH422G did not ACK the system-parameter write (0x24)");
    return;
  }

  // 0x2C = 0b0010'1100: CTP_RST low (bit1), DISP/backlight high (bit2),
  // LCD_RST high (bit3), EXIO5 high (bit5). The backlight coming on here is
  // expected — the panel has no pixel data yet, so it glows blank.
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_IO, 0x2C)) {
    fail("CH422G did not ACK the IO write (0x38)");
    return;
  }
  delay(100);

  // Drive INT low *while* the controller is in reset — this is the address
  // strap, not an interrupt operation.
  pinMode(board::PIN_TOUCH_INT, OUTPUT);
  digitalWrite(board::PIN_TOUCH_INT, LOW);
  delay(100);

  // 0x2E: same as above but CTP_RST released high. The GT911 samples INT now.
  if (!i2c_bus::writeByte(board::I2C_ADDR_CH422G_IO, 0x2E)) {
    fail("CH422G did not ACK the reset-release write (0x38)");
    return;
  }
  delay(200);

  // Hand INT back to the controller, or it can never signal a touch.
  pinMode(board::PIN_TOUCH_INT, INPUT);
  delay(50);
}

void expectAck(const ScanResult &r, uint8_t addr, bool want_write,
               bool want_read, const char *what) {
  const bool w = r.write_ack[addr];
  const bool rd = r.read_ack[addr];
  bool ok = true;
  if (want_write && !w) ok = false;
  if (want_read && !rd) ok = false;
  Serial.printf("  0x%02x %-34s write=%c read=%c   %s\n", addr, what,
                w ? 'Y' : 'n', rd ? 'Y' : 'n', ok ? "ok" : "MISSING");
}

void runScan() {
  g_report.reset_reason = esp_reset_reason();
  g_report.ok = true;
  g_report.first_failure = nullptr;

  g_report.bus_ok = i2c_bus::begin();
  if (!g_report.bus_ok) {
    fail("i2c_bus::begin() failed");
    return;
  }

  // Before anything is written. If this comes back as the 0x2E this firmware
  // leaves behind, the expander survived the reset and the pass below is a
  // warm reading, not a power-on one.
  g_report.expander_acked =
      i2c_bus::probeRead(board::I2C_ADDR_CH422G_RD, &g_report.expander_as_found);

  // A scan NACKs ~110 addresses by design. The Arduino I2C layer logs each one
  // at ERROR level; the build flags already mute it, this is belt and braces
  // in case the level is raised for debugging.
  const esp_log_level_t saved = esp_log_level_get("*");
  esp_log_level_set("*", ESP_LOG_NONE);
  scan(&g_report.cold);
  resetTouch();
  scan(&g_report.warm);
  esp_log_level_set("*", saved);

  // With IO_OE set, the read command returns the output register rather than
  // the pin state, so this confirms the write landed, not the pin levels.
  uint8_t io_state = 0;
  if (i2c_bus::probeRead(board::I2C_ADDR_CH422G_RD, &io_state)) {
    if (io_state != 0x2E) {
      fail("CH422G IO readback does not match what was written");
    }
  } else {
    fail("CH422G did not ACK the IO read (0x26)");
  }

  // If this boot really was a power-on, its as-found pass is the answer we
  // have been chasing — stash it where the imminent USB reset cannot erase it.
  if (g_report.reset_reason == ESP_RST_POWERON) {
    g_cold_expander_acked = g_report.expander_acked ? 1 : 0;
    g_cold_expander_value = g_report.expander_as_found;
    g_cold_touch_5d = g_report.cold.write_ack[board::I2C_ADDR_TOUCH] ? 1 : 0;
    g_cold_touch_14 = (g_report.cold.write_ack[0x14] ||
                       g_report.cold.read_ack[0x14])
                          ? 1
                          : 0;
    g_cold_magic = COLD_MAGIC;
  }

  const ScanResult &w = g_report.warm;
  if (!w.write_ack[board::I2C_ADDR_CH422G_SET]) fail("CH422G 0x24 absent");
  if (!w.write_ack[board::I2C_ADDR_CH422G_OC]) fail("CH422G 0x23 absent");
  if (!w.write_ack[board::I2C_ADDR_CH422G_IO]) fail("CH422G 0x38 absent");
  if (!w.read_ack[board::I2C_ADDR_CH422G_RD]) fail("CH422G 0x26 absent");
  if (!w.write_ack[board::I2C_ADDR_RTC]) fail("RTC 0x51 absent");
  if (!w.write_ack[board::I2C_ADDR_TOUCH]) fail("GT911 0x5d absent");
  if (w.write_ack[0x14] || w.read_ack[0x14]) {
    fail("something answered at 0x14 — GT911 latched the wrong address");
  }
}

void printReport() {
  Serial.println();
  Serial.println("=== waveshare_touch43b — m11 I2C scan ===");
  Serial.printf("bus      : SDA=%d SCL=%d @ %lu Hz\n", board::PIN_I2C_SDA,
                board::PIN_I2C_SCL,
                static_cast<unsigned long>(board::I2C_FREQ_HZ));
  Serial.printf("reset    : %s\n", resetReasonName(g_report.reset_reason));

  const bool cold_boot = g_report.reset_reason == ESP_RST_POWERON;
  if (g_report.expander_acked) {
    Serial.printf("CH422G IO as found: 0x%02x\n", g_report.expander_as_found);
  } else {
    Serial.println("CH422G IO as found: no ACK");
  }
  Serial.printf("as-found pass is %s\n",
                cold_boot ? "a TRUE POWER-ON reading"
                          : "a warm reading (expander kept its state)");

  if (!g_report.bus_ok) {
    Serial.println("RESULT: FAIL — I2C bus would not start");
    return;
  }

  Serial.println();
  Serial.println("-- as-found pass (nothing written yet) --");
  printGrid(g_report.cold);

  Serial.println();
  Serial.println("-- warm pass (after CH422G + GT911 reset sequence) --");
  printGrid(g_report.warm);

  Serial.println();
  Serial.println("-- expectations from SPEC.md --");
  expectAck(g_report.warm, board::I2C_ADDR_CH422G_OC, true, false,
            "CH422G write OC3..OC0");
  expectAck(g_report.warm, board::I2C_ADDR_CH422G_SET, true, false,
            "CH422G write system param");
  expectAck(g_report.warm, board::I2C_ADDR_CH422G_RD, false, true,
            "CH422G read IO7..IO0");
  expectAck(g_report.warm, board::I2C_ADDR_CH422G_IO, true, false,
            "CH422G write IO7..IO0");
  expectAck(g_report.warm, board::I2C_ADDR_RTC, true, true, "PCF85063A RTC");
  expectAck(g_report.warm, board::I2C_ADDR_TOUCH, true, true, "GT911 touch");

  // The wiki claims the expander squats 0x20-0x27 and 0x30-0x3F. Report what
  // it actually does rather than asserting the claim.
  Serial.printf(
      "  CH422G alias span: %u/8 addresses in 0x20-0x27, %u/16 in 0x30-0x3f\n",
      countAcks(g_report.warm, 0x20, 0x27),
      countAcks(g_report.warm, 0x30, 0x3f));

  // The question this milestone leaves open: is the touch controller reachable
  // from a genuine power-on without running the reset sequence at all?
  const bool touch_cold = g_report.cold.write_ack[board::I2C_ADDR_TOUCH];
  Serial.printf("  this boot: GT911 %s before the reset sequence%s\n",
                touch_cold ? "answered" : "did not answer",
                cold_boot ? "" : " (warm boot — not the real answer)");

  if (g_cold_magic == COLD_MAGIC) {
    Serial.println("  --- captured at the last true power-on ---");
    if (g_cold_expander_acked) {
      Serial.printf("  CH422G IO register at power-on : 0x%02x\n",
                    g_cold_expander_value);
    } else {
      Serial.println("  CH422G IO register at power-on : no ACK");
    }
    Serial.printf("  GT911 at 0x5d before any reset : %s\n",
                  g_cold_touch_5d ? "YES" : "no");
    Serial.printf("  anything at 0x14 before reset  : %s\n",
                  g_cold_touch_14 ? "YES" : "no");
  } else {
    Serial.println("  no power-on capture yet. If unplugging USB does not "
                   "power the board down, a battery is fitted and SW1 is ON — "
                   "switch it off, or pull the cell.");
  }

  if (g_report.first_failure != nullptr) {
    Serial.printf("  FAIL: %s\n", g_report.first_failure);
  }
  Serial.println(g_report.ok ? "RESULT: PASS" : "RESULT: FAIL — see above");
}

}  // namespace

void setup() {
  Serial.begin(115200);
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  delay(200);
  runScan();
  printReport();
}

void loop() {
  // Reprint rather than idle: after a power cycle nobody is attached yet, and
  // the boot report would otherwise be lost.
  delay(5000);
  printReport();
}
