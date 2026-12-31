// m10 — skeleton bring-up.
//
// Proves the three things every later milestone assumes: the board boots the
// image we flashed, USB-CDC logging works with no UART bridge in the picture,
// and the octal PSRAM is fully present and writable. Nothing else is touched;
// no I2C, no display, no expander.
//
// The PSRAM check is not cosmetic. This board's framebuffer is 800*480*2 =
// 768 KB and must live in PSRAM, and the vendor LVGL port wants two of them.
// If PSRAM is short or unwritable, m13 fails in ways that look like display
// timing bugs, so we prove it here with a real framebuffer-sized allocation.

#include <Arduino.h>
#include <esp_chip_info.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

#include "board_pins.h"

namespace {

constexpr uint32_t EXPECTED_PSRAM_BYTES = 8u * 1024 * 1024;
constexpr uint32_t EXPECTED_FLASH_BYTES = 16u * 1024 * 1024;
constexpr size_t FRAMEBUFFER_BYTES =
    static_cast<size_t>(board::LCD_H_RES) * board::LCD_V_RES * 2;

// PSRAM is reported a little under the nominal size once the cache and any
// early allocations are accounted for, so compare against a floor rather than
// demanding an exact figure.
constexpr uint32_t PSRAM_FLOOR_BYTES = 7u * 1024 * 1024;

bool g_all_ok = true;

void fail(const char *what) {
  g_all_ok = false;
  Serial.printf("  FAIL: %s\n", what);
}

const char *reset_reason_name(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_EXT:      return "external pin";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "panic";
    case ESP_RST_INT_WDT:  return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT:      return "other watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep wake";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO:     return "sdio";
    // The USB one is what a `pio run -t upload` leaves behind on this board,
    // so it is the reason we see most often — not an anomaly.
    case ESP_RST_USB:      return "USB peripheral";
    case ESP_RST_JTAG:     return "JTAG";
    case ESP_RST_EFUSE:    return "efuse error";
    case ESP_RST_PWR_GLITCH: return "power glitch";
    case ESP_RST_CPU_LOCKUP: return "CPU lockup";
    default:               return "unknown";
  }
}

void report_chip() {
  esp_chip_info_t info;
  esp_chip_info(&info);
  Serial.printf("chip     : ESP32-S3 rev %d, %d core(s) @ %lu MHz\n",
                info.revision, info.cores,
                static_cast<unsigned long>(getCpuFrequencyMhz()));
  Serial.printf("reset    : %s\n", reset_reason_name(esp_reset_reason()));
  Serial.printf("sdk      : %s\n", esp_get_idf_version());
}

void check_flash() {
  const uint32_t size = ESP.getFlashChipSize();
  Serial.printf("flash    : %lu bytes (%lu MB)\n",
                static_cast<unsigned long>(size),
                static_cast<unsigned long>(size / (1024 * 1024)));
  if (size != EXPECTED_FLASH_BYTES) {
    fail("flash is not 16 MB — check board_upload.flash_size and memory_type");
  }
}

void check_psram() {
  const size_t total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
  const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);

  Serial.printf("psram    : %u bytes total (%.2f MB), largest free block %u\n",
                static_cast<unsigned>(total),
                total / (1024.0 * 1024.0), static_cast<unsigned>(largest));

  if (total == 0) {
    fail("no PSRAM detected — check -DBOARD_HAS_PSRAM and memory_type=qio_opi");
    return;
  }
  if (total < PSRAM_FLOOR_BYTES) {
    Serial.printf("  expected ~%lu bytes\n",
                  static_cast<unsigned long>(EXPECTED_PSRAM_BYTES));
    fail("PSRAM smaller than expected — octal mode may not be active");
    return;
  }

  // A framebuffer-sized allocation, written and read back. Catches a PSRAM
  // that enumerates but does not actually work at the configured clock.
  uint16_t *fb = static_cast<uint16_t *>(
      heap_caps_malloc(FRAMEBUFFER_BYTES, MALLOC_CAP_SPIRAM));
  if (fb == nullptr) {
    fail("could not allocate a 768 KB framebuffer in PSRAM");
    return;
  }

  const size_t pixels = FRAMEBUFFER_BYTES / sizeof(uint16_t);
  for (size_t i = 0; i < pixels; ++i) {
    fb[i] = static_cast<uint16_t>(i * 2654435761u >> 16);
  }
  size_t bad = 0;
  for (size_t i = 0; i < pixels; ++i) {
    if (fb[i] != static_cast<uint16_t>(i * 2654435761u >> 16)) {
      ++bad;
    }
  }
  heap_caps_free(fb);

  if (bad != 0) {
    Serial.printf("  %u of %u words read back wrong\n",
                  static_cast<unsigned>(bad), static_cast<unsigned>(pixels));
    fail("PSRAM framebuffer read-back mismatch");
  } else {
    Serial.printf("psram rw : %u bytes written and verified (framebuffer size)\n",
                  static_cast<unsigned>(FRAMEBUFFER_BYTES));
  }
}

void report_internal_heap() {
  Serial.printf("int heap : %u free, %u largest block\n",
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(
                    heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
}

}  // namespace

void setup() {
  Serial.begin(115200);
  // Give the host a moment to enumerate, but never block on it: the board has
  // to keep booting when nothing is attached.
  const uint32_t deadline = millis() + 3000;
  while (!Serial && millis() < deadline) {
    delay(10);
  }
  delay(200);

  Serial.println();
  Serial.println("=== waveshare_touch43b — m10 skeleton ===");
  report_chip();
  check_flash();
  check_psram();
  report_internal_heap();

  Serial.println(g_all_ok ? "RESULT: PASS" : "RESULT: FAIL — see above");
}

void loop() {
  static uint32_t beat = 0;
  Serial.printf("[%lu] alive, uptime %lus, int heap %u, psram free %u\n",
                static_cast<unsigned long>(++beat),
                static_cast<unsigned long>(millis() / 1000),
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
  delay(5000);
}
