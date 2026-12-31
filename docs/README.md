# docs/ — reference material for waveshare_touch43b

Links to the reference material of **Phase 0 hardware discovery** and the
Phase 1 bring-up, and what each source settled. `SPEC.md` (project root)
is the distilled, authoritative summary.

The documents themselves are not in this repository, because most of them
may not be redistributed. `files.waveshare.com` may be blocked by a DNS
filter; it resolves on public DNS.

One file here is not reference material: **`kraken.conf.example`**, the
template for the product's configuration file on the microSD card — see
the last section.

## Datasheets

| File | What it is | Why it matters |
|---|---|---|
| [`ESP32-S3-Touch-LCD-4.3B-Sch.pdf`](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-4.3B/ESP32-S3-Touch-LCD-4.3B-Sch.pdf) | **The schematic — primary source of truth** | Altium export, 2024-10-23. Page 1 is the circuit (pages 2–3 are PCB layers). Carries a hidden **netlist annotation layer** (`NL<net>` / `PI<refdes><pin>` text) that can be machine-extracted with `pdftotext -raw`; that is the schematic's actual connectivity. Cross-check anything extracted that way against the rendered symbols — unnamed nets merge together in the extraction. |
| [`CH422DS1_EN.pdf`](https://files.waveshare.com/wiki/common/CH422DS1_EN.pdf) | CH422G IO expander | §6 defines the command set. The chip has **no device address** — the I2C address byte *is* the command (0x24/0x23/0x38/0x26). |
| [`GT911_EN_Datasheet.pdf`](https://files.waveshare.com/wiki/common/GT911_EN_Datasheet.pdf) | Capacitive touch controller | Address latch behaviour at reset (0x5D vs 0x14). |
| [`ST7262.pdf`](https://files.waveshare.com/wiki/common/ST7262.pdf) | Panel driver IC | RGB timing. Dumb panel — no control channel. |
| [`TJA1051.pdf`](https://files.waveshare.com/wiki/common/TJA1051.pdf) | CAN transceiver | Confirms the **/3** variant: `VIO` is a separate 3V3 supply, so logic pins are 3.3 V-native. |
| [`Esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf`](https://documentation.espressif.com/esp32-s3-wroom-1_wroom-1u_datasheet_en.pdf) | WROOM-1 module | Module pin numbers ↔ GPIO numbers, used to decode the schematic's U9 symbol. |
| [`esp32-s3_datasheet_en.pdf`](https://documentation.espressif.com/esp32-s3_datasheet_en.pdf) | ESP32-S3 SoC | registers and electrical limits |
| [`esp32-s3_technical_reference_manual_en.pdf`](https://documentation.espressif.com/esp32-s3_technical_reference_manual_en.pdf) | ESP32-S3 TRM | registers and electrical limits |
| [`4in3B_Drawing.zip`](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-4.3B/ESP32-S3-Touch-LCD-4in3B_Drawing.zip) | Waveshare's drawing package for the board (published as `ESP32-S3-Touch-LCD-4in3B_Drawing.zip`, dated 2024-05-14) | Added 2026-09-06 while settling the coin-cell question (SPEC, "The schematic is current, and it does show the coin cell"); it is older than the schematic. |

**Not pulled, and why:** the SP3485EN (RS485), CS8501 (battery
charge/boost), AP3032 (backlight boost), SY8293 (buck) and SGM2212
(LDO) datasheets are not published on the wiki Resources page. Their
roles were read off the schematic and none of them is software-visible
— nothing on the MCU talks to them. Fetch from the manufacturer if a
Phase-1 measurement ever needs a spec number.

## Vendor code

From [`ESP32-S3-Touch-LCD-4.3B-BOX-Demo.zip`](https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-4.3B/ESP32-S3-Touch-LCD-4.3B-BOX-Demo.zip) (the wiki's "Demo" link;
the "esp32_package_arduino" Google Drive link next to it is only the
Arduino offline installer, not code).

**Trust order inside the vendor code:** the Espressif board profile and
the register-level init sequences over any README, Kconfig default, or
prose.

| File | What it settles |
|---|---|
| `arduino/BOARD_WAVESHARE_ESP32_S3_TOUCH_LCD_4_3_B.h` | **The canonical board config.** Espressif's `ESP32_Display_Panel` profile for exactly this board: ST7262, 800×480, PCLK/porches, the 16 RGB data pins, GT911, CH422G at 0x20, backlight as `SWITCH_EXPANDER` on bit 2. |
| `arduino/esp_io_expander_ch422g.{c,h}` | Espressif's CH422G port. Keeps a shadow of the mode register and exposes `set_all_input`/`set_all_output` honestly. **Follow this one, not the vendor's.** |
| `esp-idf/display/waveshare_rgb_lcd_port.{c,h}` | `esp_lcd_rgb_panel_config_t` values, and the **GT911 reset + address-latch sequence** (CH422G writes interleaved with GPIO4). |
| `esp-idf/display/Kconfig.projbuild`, `sdkconfig.defaults` | Bounce-buffer height (10 lines) and the PSRAM/flash build config. |
| `esp-idf/ioexpander/CH422G.{c,h}` | Vendor CH422G driver. Useful for the address/bit constants and its comments naming each EXIO. **Contains a bug** — `CH422G_od_output()` writes `OD_EN & 0x00`, clearing `IO_OE` as a side effect. |
| `esp-idf/ioexpander/main.c` | The IO_Test demo — shows the DI/DO round trip and the mandatory ≥1 ms delay after a direction flip. |
| `esp-idf/sdcard/sd_card.{c,h}`, `sdkconfig.defaults` | SPI pins (11/12/13) and the **`gpio_cs = -1` + hold EXIO4 low** approach. |
| `esp-idf/rs485/uart_echo_example_main.c`, `sdkconfig.defaults` | RS485 is a **plain UART** on RX=43/TX=44 — no direction handling anywhere, confirming the hardware auto-direction circuit. |
| `esp-idf/twai/waveshare_twai_port.{c,h}`, `sdkconfig.defaults` | TWAI TX=15/RX=16. |
| `esp-idf/rtc/rtc_pcf85063a.h` | RTC at 0x51 and its register map. Its Control_1 bit list leaves out the 12/24-hour bit, and the vendor driver never checks the oscillator-stopped flag; `src/drivers/rtc_pcf85063` handles both (SPEC, RTC section). |

**Careful with the example Kconfig defaults**: those are Espressif's
generic per-target values (SD on GPIO 35/36/37, TWAI on 21/22, …) and
are *wrong* for this board. The real values are in each example's
`sdkconfig.defaults`, and every one of them was cross-checked against
the schematic.

## Third-party code

Trust third-party sources for command-sequence/behaviour logic, **never
for pin assignments**.

| File | What it settles |
|---|---|
| [`esp_lcd_touch_gt911.{c,h}`](https://github.com/espressif/esp-bsp/tree/master/components/lcd_touch/esp_lcd_touch_gt911) | Espressif's GT911 driver (Apache-2.0), used during m14. The GT911 datasheet documents the I2C protocol but Rev.09 dropped the register map, so the register addresses and semantics in `src/drivers/touch_gt911` (product id at 0x8140, status at 0x814E, points from 0x814F, the mandatory status clear) follow this file. Pin assignments come from the schematic, not from this file. |

## Other sources

- https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-4.3B — used for the
  published I2C address map (0x20–0x27, 0x30–0x3F, 0x51, 0x5D) and the
  frame-rate / menuconfig notes. Its pin tables were not used.
  Note its "PCLK 21 MHz" figure refers to the 1024×600 panel variant;
  the 800×480 board runs at 16 MHz.
- https://docs.waveshare.com/ESP32-S3-Touch-LCD-4.3B — docs platform.
- https://www.waveshare.com/esp32-s3-touch-lcd-4.3b.htm — product page,
  not authoritative on anything.

## kraken.conf.example

The template for `/kraken.conf` on the microSD card — the product's
runtime configuration: WiFi credentials, the Kraken API key, valuation
currency, chart interval, display time zone, night mode, the watchlist
and card-defined price alarms. Its comments document every key the
parser accepts; the parser itself is `src/drivers/config_store.cpp`, and
the project `README.md` has the summary table.

The example contains placeholders only. A filled-in copy holds
credentials and belongs on the card, never in the repository.

Versions up to v1.0.1 kept a second file on the card, `/alarms.conf`, for
alarms set on the touchscreen. It is still read when settings are loaded
from the card, and no longer written.
