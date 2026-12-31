#include "sdcard.h"

#include <Arduino.h>
#include <driver/sdspi_host.h>
#include <driver/spi_common.h>
#include <esp_vfs_fat.h>
#include <sdmmc_cmd.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#include "board_pins.h"
#include "ioexp_ch422g.h"

namespace sdcard {
namespace {

// A macro, not a constexpr array, so paths under it can be built by
// string-literal concatenation at compile time.
#define MOUNT_POINT "/sd"
constexpr spi_host_device_t HOST = SPI2_HOST;

char g_err[96] = "";
sdmmc_card_t *g_card = nullptr;
bool g_bus_ready = false;
Info g_info = {};

void setErr(const char *what) {
  snprintf(g_err, sizeof(g_err), "%s (errno %d: %s)", what, errno,
           strerror(errno));
}

}  // namespace

const char *lastError() { return g_err; }

bool begin(int max_freq_khz) {
  if (g_card != nullptr) {
    return true;
  }

  // Assert CS once and leave it. EXIO4 is active low, and it stays low for the
  // whole life of the mount — see the header for why this is safe here and
  // what it costs elsewhere.
  if (!ch422g::setIoBit(board::EXIO_SD_CS, false)) {
    return false;
  }

  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = HOST;
  host.max_freq_khz = max_freq_khz;

  if (!g_bus_ready) {
    spi_bus_config_t bus = {};
    bus.mosi_io_num = board::PIN_SD_MOSI;
    bus.miso_io_num = board::PIN_SD_MISO;
    bus.sclk_io_num = board::PIN_SD_SCK;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 4096;
    if (spi_bus_initialize(HOST, &bus, SDSPI_DEFAULT_DMA) != ESP_OK) {
      return false;
    }
    g_bus_ready = true;
  }

  sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot.host_id = HOST;
  // No GPIO chip select exists on this board; the expander already holds it.
  slot.gpio_cs = GPIO_NUM_NC;

  esp_vfs_fat_sdmmc_mount_config_t mount = {};
  // Never reformat on a failed mount. A mount failure here is far more likely
  // to mean "no card" — there is no card-detect line to tell us otherwise —
  // than "corrupt filesystem", and erasing the user's card to find out is not
  // a trade worth making.
  mount.format_if_mount_failed = false;
  mount.max_files = 4;
  mount.allocation_unit_size = 16 * 1024;

  if (esp_vfs_fat_sdspi_mount(MOUNT_POINT, &host, &slot, &mount, &g_card) !=
      ESP_OK) {
    g_card = nullptr;
    return false;
  }

  memset(&g_info, 0, sizeof(g_info));
  strncpy(g_info.name, g_card->cid.name, sizeof(g_info.name) - 1);
  g_info.capacity_bytes = static_cast<uint64_t>(g_card->csd.capacity) *
                          g_card->csd.sector_size;
  g_info.speed_khz = g_card->max_freq_khz;
  g_info.block_size = g_card->csd.sector_size;
  g_info.is_sdhc = (g_card->ocr & (1u << 30)) != 0;
  return true;
}

void end() {
  if (g_card != nullptr) {
    esp_vfs_fat_sdcard_unmount(MOUNT_POINT, g_card);
    g_card = nullptr;
  }
  // Deassert, so a later readPins() cannot silently look like it was harmless.
  ch422g::setIoBit(board::EXIO_SD_CS, true);
}

bool mounted() { return g_card != nullptr; }

const Info &info() { return g_info; }

bool selfTest(size_t bytes, float *write_kbs, float *read_kbs) {
  if (g_card == nullptr) {
    return false;
  }
  constexpr size_t CHUNK = 4096;
  static uint8_t buf[CHUNK];
  for (size_t i = 0; i < CHUNK; ++i) {
    // A pattern that changes within the chunk, so a mismatch shows up even if
    // a whole block is written to the wrong place.
    buf[i] = static_cast<uint8_t>(i * 31 + 7);
  }

  const char *path = MOUNT_POINT "/m16test.bin";
  errno = 0;
  FILE *f = fopen(path, "wb");
  if (f == nullptr) {
    setErr("fopen for write failed");
    return false;
  }
  const uint32_t w0 = millis();
  size_t written = 0;
  while (written < bytes) {
    const size_t n = (bytes - written) < CHUNK ? (bytes - written) : CHUNK;
    if (fwrite(buf, 1, n, f) != n) {
      setErr("fwrite failed");
      fclose(f);
      return false;
    }
    written += n;
  }
  fflush(f);
  fsync(fileno(f));
  fclose(f);
  const uint32_t w_ms = millis() - w0;

  errno = 0;
  f = fopen(path, "rb");
  if (f == nullptr) {
    setErr("fopen for read failed");
    return false;
  }
  static uint8_t rd[CHUNK];
  const uint32_t r0 = millis();
  size_t read_total = 0;
  bool ok = true;
  while (read_total < bytes) {
    const size_t n = (bytes - read_total) < CHUNK ? (bytes - read_total) : CHUNK;
    if (fread(rd, 1, n, f) != n) {
      setErr("fread failed");
      ok = false;
      break;
    }
    if (memcmp(rd, buf, n) != 0) {
      snprintf(g_err, sizeof(g_err), "data mismatch at byte %u",
               static_cast<unsigned>(read_total));
      ok = false;
      break;
    }
    read_total += n;
  }
  const uint32_t r_ms = millis() - r0;
  fclose(f);

  if (write_kbs != nullptr) {
    *write_kbs = w_ms > 0 ? (bytes / 1024.0f) * 1000.0f / w_ms : 0.0f;
  }
  if (read_kbs != nullptr) {
    *read_kbs = r_ms > 0 ? (bytes / 1024.0f) * 1000.0f / r_ms : 0.0f;
  }
  return ok;
}

}  // namespace sdcard
