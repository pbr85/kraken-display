// m16 — microSD over SPI, and the SD_CS hazard made concrete.
//
// m12 measured that clearing the CH422G's IO_OE floats every expander pin
// high, which deasserts SD_CS. That was reasoning from a pin reading; whether
// it actually breaks card I/O was left open. This test answers it directly:
// it runs the same write/verify twice, the second time with a background task
// flipping the expander's direction every few milliseconds, and compares.
//
// Note there is no card-detect line on this board, so "no card" and "card
// broken" look identical from here — the test says so rather than guessing.

#include <Arduino.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "board_pins.h"
#include "drivers/i2c_bus.h"
#include "drivers/ioexp_ch422g.h"
#include "drivers/sdcard.h"

namespace {

bool g_ok = true;

void fail(const char *what) {
  g_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

volatile bool g_flip_running = false;
volatile uint32_t g_flip_count = 0;
volatile uint32_t g_flip_failed = 0;

// Hammers the expander's global direction flip, which is the thing that
// momentarily releases SD_CS. This is the realistic shape of the hazard: some
// unrelated task wanting to read the isolated inputs while the card is busy.
void flipTask(void *) {
  while (g_flip_running) {
    uint8_t pins = 0;
    if (!ch422g::readPins(&pins)) {
      ++g_flip_failed;
    }
    ++g_flip_count;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  vTaskDelete(nullptr);
}

void reportInfo() {
  const sdcard::Info &i = sdcard::info();
  Serial.printf("card     : \"%s\" %s, %.2f GB, %u-byte blocks, %lu kHz\n",
                i.name, i.is_sdhc ? "SDHC/SDXC" : "SDSC",
                i.capacity_bytes / (1024.0 * 1024.0 * 1024.0), i.block_size,
                static_cast<unsigned long>(i.speed_khz));
}

bool runSelfTest(const char *label, size_t bytes) {
  float w = 0, r = 0;
  const bool ok = sdcard::selfTest(bytes, &w, &r);
  Serial.printf("  %-22s %s   write %.0f KB/s, read %.0f KB/s\n", label,
                ok ? "verified" : "FAILED", w, r);
  if (!ok) {
    Serial.printf("    reason: %s\n", sdcard::lastError());
  }
  return ok;
}

void run() {
  g_ok = true;
  Serial.println();
  Serial.println("=== waveshare_touch43b — m16 microSD ===");

  if (!i2c_bus::begin() || !ch422g::begin()) {
    fail("expander bring-up failed — SD_CS lives on it");
    return;
  }

  Serial.printf("pins     : MOSI=%d SCK=%d MISO=%d, CS=EXIO%u on the expander\n",
                board::PIN_SD_MOSI, board::PIN_SD_SCK, board::PIN_SD_MISO,
                board::EXIO_SD_CS);

  // --- 1. Find the fastest clock this board actually sustains -------------
  //
  // 20 MHz is the top of the SDSPI range and it turned out to be MARGINAL
  // here: the very first run passed at 908 KB/s and every run afterwards
  // failed with EIO on the first write, while 4 MHz worked immediately. A
  // single pass at a given clock therefore proves nothing — each candidate is
  // run three times and only 3/3 counts.
  static const int CLOCKS[] = {20000, 16000, 10000, 8000, 4000};
  int best = 0;
  float best_w = 0, best_r = 0;
  bool have_card = false;

  Serial.println();
  Serial.println("-- clock sweep: 3 consecutive passes required --");
  for (unsigned c = 0; c < sizeof(CLOCKS) / sizeof(CLOCKS[0]); ++c) {
    sdcard::end();
    if (!sdcard::begin(CLOCKS[c])) {
      Serial.printf("  %5d kHz  mount failed\n", CLOCKS[c]);
      continue;
    }
    have_card = true;
    if (c == 0) {
      reportInfo();
    }
    int passes = 0;
    float w = 0, r = 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
      float aw = 0, ar = 0;
      if (sdcard::selfTest(128 * 1024, &aw, &ar)) {
        ++passes;
        w = aw;
        r = ar;
      }
    }
    Serial.printf("  %5d kHz  %d/3 passes", CLOCKS[c], passes);
    if (passes == 3) {
      Serial.printf("   write %.0f KB/s, read %.0f KB/s\n", w, r);
      if (best == 0) {
        best = CLOCKS[c];
        best_w = w;
        best_r = r;
      }
    } else {
      Serial.printf("   last error: %s\n", sdcard::lastError());
    }
  }

  if (!have_card) {
    Serial.println();
    Serial.println("  No card answered. There is no card-detect line on this");
    Serial.println("  board, so this means either no card is inserted, or the");
    Serial.println("  card/filesystem is unreadable — they are indistinguishable");
    Serial.println("  from software. Insert a FAT-formatted card.");
    fail("SD mount failed");
    return;
  }
  if (best == 0) {
    fail("no clock in the sweep gave three consecutive clean passes");
    return;
  }
  Serial.printf("  => fastest reliable clock: %d kHz (%.0f KB/s write, "
                "%.0f KB/s read)\n", best, best_w, best_r);

  // --- 2. The SD_CS hazard, at a clock now proven stable ------------------
  sdcard::end();
  if (!sdcard::begin(best)) {
    fail("could not remount at the chosen clock");
    return;
  }
  Serial.println();
  Serial.println("-- hazard: same test, with the expander direction flipping --");
  Serial.println("   A background task calls ch422g::readPins() every 5 ms.");
  Serial.println("   Each call floats SD_CS high for ~1.5 ms.");
  g_flip_running = true;
  g_flip_count = 0;
  g_flip_failed = 0;
  TaskHandle_t task = nullptr;
  xTaskCreatePinnedToCore(flipTask, "flip", 4096, nullptr, 5, &task, 0);

  const bool disturbed = runSelfTest("while flipping", 128 * 1024);

  g_flip_running = false;
  delay(100);
  Serial.printf("  %lu direction flips during the test, %lu of them failed\n",
                static_cast<unsigned long>(g_flip_count),
                static_cast<unsigned long>(g_flip_failed));

  Serial.println();
  if (disturbed) {
    Serial.println("  => the card SURVIVED the flips. The hazard is real in");
    Serial.println("     principle but did not bite at this flip rate: the");
    Serial.println("     ~1.5 ms window rarely lands inside a transaction.");
    Serial.println("     Do not read this as permission — it is a race.");
  } else {
    Serial.println("  => the card FAILED while the expander was flipping, at a");
    Serial.println("     clock that had just passed three times in a row. SD_CS");
    Serial.println("     deassertion mid-transaction is confirmed harmful.");
  }

  // --- 3. Prove the card is still usable afterwards -----------------------
  Serial.println();
  Serial.println("-- recovery: repeat undisturbed --");
  sdcard::end();
  if (!sdcard::begin(best) || !runSelfTest("after the flips", 128 * 1024)) {
    fail("the card did not recover after the disturbance");
  }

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
  // Always re-run, pass or fail. Two reasons: with no card-detect line the
  // only way to notice a card appearing is to try again, and a result printed
  // once at boot is a result nobody sees — the report has to still be there
  // whenever someone attaches. Falling silent after a success was exactly the
  // mistake that lost the first successful run.
  delay(12000);
  run();
}
