# waveshare_touch43b — Project Specification

## Overview

Firmware project for the Waveshare **ESP32-S3-Touch-LCD-4.3B** dev
board.

**Where this document stands (updated 2026-12-28).** All three phases
are recorded here, in the order they happened: Phase 0 (hardware
discovery), Phase 1 (driver bring-up, m10–m19, then LVGL in m20) and
Phase 2 (the product — a read-only Kraken portfolio and market display,
m21–m29 and the work after it, last entry 2026-09-09). It is a dated lab
record as much as a specification: measurements, decisions and failed
hypotheses stay as they were written, and **later sections supersede
earlier ones**. Where that happened, the earlier text carries a
"Later state" note pointing forward. For a short description of what
the firmware does today, see `README.md`.

The hardware sections that follow are the Phase 0 result: every line in
them is backed by the schematic netlist, a component symbol on the
schematic, a chip datasheet, or vendor register-level driver source —
see `docs/README.md` for the local copies. Claims that still need live
hardware to settle are collected under "Still unverified — needs the
board"; there were four, and one is still open (the RS485 `RO` level).

The board is a 4.3" IPS colour capacitive-touch panel with industrial
buses (CAN, RS485, isolated DI/DO), aimed at HMI applications. It is a
**different class of device** from the sibling `waveshare_rlcd42` (a
reflective mono SPI LCD with audio): none of that project's
display/audio/battery driver work applies here. What is shared is the
ESP32-S3 SoC and the working method — see `CLAUDE.md`.

Toolchain: PlatformIO, `framework = arduino`, `platform = espressif32`
(pioarduino fork), C++ — same conventions as the sibling project. The
product environments additionally rebuild the core's IDF libraries with
`custom_sdkconfig` (HybridCompile, 2026-09-06 — see "The toolchain
change, done").

~~**Product scope (Phase 2) is still undefined.**~~ **Scoped 2026-09-06**
— see "Phase 2 — the product". It is not the sibling's HA-display /
timetrack-gateway product.

---

## Sources

Ranked by trust. Schematic and register-level driver source outrank
prose documentation and even the schematic's own summary tables.

1. **Schematic (primary source of truth)** —
   `ESP32-S3-Touch-LCD-4.3B-Sch.pdf` (Altium export,
   2024-10-23). Page 1 is the circuit; pages 2–3 are PCB layers.
   The PDF carries Altium's **embedded netlist annotation layer**
   (`NL<net>` / `PI<refdes><pin>` hidden text), which is the schematic's
   actual connectivity and was machine-extracted, then cross-checked
   against the rendered component symbols and against the sheet's own
   GPIO-allocation table. All three agree on every signal below.
2. **Vendor demo code (register-level)** — linked in `docs/README.md`.
   The Espressif `ESP32_Display_Panel` **board profile** for exactly
   this board (`arduino/BOARD_WAVESHARE_ESP32_S3_TOUCH_LCD_4_3_B.h`) is
   the canonical panel/touch/expander config; the ESP-IDF examples
   supply the per-peripheral pin and init sequences.
3. **Chip datasheets** — linked in `docs/README.md`: CH422G, GT911, ST7262,
   TJA1051, ESP32-S3 SoC/TRM, WROOM-1 module.
4. **Wiki**: https://www.waveshare.com/wiki/ESP32-S3-Touch-LCD-4.3B —
   used only for the published I2C address map and the performance
   notes. Its pin tables were *not* used as a source.
5. **Product page** — not used.

### The schematic is current, and it does show the coin cell

**Resolved 2026-09-06.** Re-downloaded from Waveshare and compared:
our copy is **byte-identical** (md5 `e31bd5ce…`) to the published one.
There is no newer export, and the drawing package
(`ESP32-S3-Touch-LCD-4in3B_Drawing.zip`)
is older still — 2024-05-14.

So the document was never stale. The CR927 holder **is** in it, drawn as
`BAT1` on the RTC block. I misread it as the LiPo connector and then
argued from its supposed absence. Two mistakes stacked: a bad extraction,
and treating "I did not find it" as "it is not there".

The lesson kept here is the second one. **Absence of a part in an
extraction is not evidence of its absence in the design** — and when a
user reports what is physically soldered to the board in front of them,
that outranks any reading of a document.

`files.waveshare.com` is a CNAME to `ws-wikien-file.oss-us-west-1.aliyuncs.com`,
which the user's network DNS blackholes to `0.0.0.0`; it resolves on
public DNS. Source URLs, if it ever needs refreshing:

- schematic: `https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-4.3B/ESP32-S3-Touch-LCD-4.3B-Sch.pdf`
- drawings:  `https://files.waveshare.com/wiki/ESP32-S3-Touch-LCD-4.3B/ESP32-S3-Touch-LCD-4in3B_Drawing.zip`

### Where the sources disagree

- **Pixel clock.** The wiki quotes "PCLK 21 MHz". The vendor board
  profile and the ESP-IDF example both use **16 MHz for the 800×480
  panel** and reserve 21 MHz for the 1024×600 variant of the same
  board. Trust the code: **16 MHz**.
- **Vendor example Kconfig defaults are Espressif's generic ones**
  (e.g. SD on GPIO 35/36/37) and are wrong for this board. The real
  values live in each example's `sdkconfig.defaults`. Only those were
  used, and each was confirmed against the schematic.

---

## MCU

- **ESP32-S3-WROOM-1-N16R8** (U9): dual Xtensa LX7 @ 240 MHz, 512 KB
  SRAM, 384 KB ROM.
- **16 MB flash (quad), 8 MB PSRAM (octal, OPI)** → PlatformIO
  `memory_type = qio_opi`.
- WiFi 2.4 GHz + Bluetooth 5 (LE).
- Native USB on GPIO19/20 → USB-C connector through 0 Ω links R27/R28.
  **There is no USB-UART bridge chip on this board** (no CH343/CP210x
  in the BOM) — flashing and logging are native USB-CDC only.

### Every usable GPIO is allocated

All 33 pins the N16R8 module exposes are used. **There are no spare
GPIOs.** Any Phase-2 feature needing a new line must take a CH422G bit
(EXIO6, EXIO7, OC2, OC3 are the only free ones) or share an existing
bus.

---

## Full GPIO map

The authoritative pin table. `src/board_pins.h` (Phase 1) is generated
from this, not the other way round.

| ESP32-S3 | WROOM pin | Signal | Subsystem | Notes |
|---|---|---|---|---|
| GPIO0  | 27 | LCD **G3** | Display | also **BOOT button** (K2), 10 K pull-up (R87) |
| GPIO1  | 39 | LCD **R3** | Display | |
| GPIO2  | 38 | LCD **R4** | Display | |
| GPIO3  | 15 | LCD **VSYNC** | Display | strapping pin, left floating (R88/R92 both NC) |
| GPIO4  | 4  | **CTP_IRQ** | Touch | GT911 INT; also drives the address latch at reset |
| GPIO5  | 5  | LCD **DE** | Display | |
| GPIO6  | 6  | **RTC_INT** | RTC | PCF85063A interrupt |
| GPIO7  | 7  | LCD **PCLK** | Display | |
| GPIO8  | 12 | **I2C SDA** | I2C | shared: CH422G + GT911 + RTC + header |
| GPIO9  | 17 | **I2C SCL** | I2C | shared |
| GPIO10 | 18 | LCD **B7** | Display | |
| GPIO11 | 19 | **SD MOSI** | microSD | 0 Ω R106, 10 K pull-up |
| GPIO12 | 20 | **SD SCK** | microSD | 0 Ω R107, 10 K pull-up |
| GPIO13 | 21 | **SD MISO** | microSD | 0 Ω R108, 10 K pull-up |
| GPIO14 | 22 | LCD **B3** | Display | |
| GPIO15 | 8  | **CAN TX** | CAN | TJA1051 TXD |
| GPIO16 | 9  | **CAN RX** | CAN | TJA1051 RXD |
| GPIO17 | 10 | LCD **B6** | Display | |
| GPIO18 | 11 | LCD **B5** | Display | |
| GPIO19 | 13 | **USB D−** | USB | fixed function |
| GPIO20 | 14 | **USB D+** | USB | fixed function |
| GPIO21 | 23 | LCD **G7** | Display | |
| GPIO38 | 31 | LCD **B4** | Display | |
| GPIO39 | 32 | LCD **G2** | Display | |
| GPIO40 | 33 | LCD **R7** | Display | |
| GPIO41 | 34 | LCD **R6** | Display | |
| GPIO42 | 35 | LCD **R5** | Display | |
| GPIO43 | 37 | **RS485 RX** | RS485 | module pin is TXD0 — see the UART0 warning below |
| GPIO44 | 36 | **RS485 TX** | RS485 | module pin is RXD0 |
| GPIO45 | 26 | LCD **G4** | Display | strapping pin, 10 K pull-**down** (R93) |
| GPIO46 | 16 | LCD **HSYNC** | Display | strapping pin, 10 K pull-**down** (R94) |
| GPIO47 | 24 | LCD **G6** | Display | |
| GPIO48 | 25 | LCD **G5** | Display | |
| EN     | 3  | **RESET button** (K1) | — | 10 K pull-up R38, 100 nF C38 |

CH422G expander lines (all reached over I2C, never as GPIOs):

| Expander bit | CH422G pin | Signal | Notes |
|---|---|---|---|
| EXIO0 | IO0 (12) | **DI0** | isolated digital **input** (opto T5) |
| EXIO1 | IO1 (13) | **CTP_RST** | GT911 reset, via 100 Ω R22 |
| EXIO2 | IO2 (15) | **DISP / backlight** | drives panel DISP *and* backlight boost CTRL |
| EXIO3 | IO3 (16) | **LCD_RST** | panel reset, via 100 Ω R20 |
| EXIO4 | IO4 (1)  | **SD_CS** | active low, via 100 Ω R18 |
| EXIO5 | IO5 (2)  | **DI1** | isolated digital **input** (opto T6) |
| EXIO6 | IO6 (3)  | — | **not connected — free** |
| EXIO7 | IO7 (4)  | — | **not connected — free** |
| OD0 | OC0 (8) | **DO0** | isolated open-drain **output** (opto T1), via 100 Ω R24 |
| OD1 | OC1 (9) | **DO1** | isolated open-drain **output** (opto T3), via 100 Ω R25 |
| — | OC2 (10) | — | **not connected — free** |
| — | OC3 (11) | — | **not connected — free** |

---

## Display — 4.3" IPS, 800×480, RGB565 parallel

- Panel controller: **ST7262** (on-glass). It is a **dumb RGB panel** —
  there is no SPI/serial control channel. The vendor board profile sets
  `RGB_USE_CONTROL_PANEL = 0`; nothing is configurable at runtime
  beyond the RGB timing.
- Connector **PORT1**, 40-pin FPC, panel VCC = 3V3.
- **16-bit RGB565.** The panel's low colour bits are physically absent:
  R0–R2, G0–G1 and B0–B2 are unconnected on the FPC. Wired lines are
  R3–R7 (5), G2–G7 (6), B3–B7 (5).
- **The panel's FPC pin 35 is labelled `NC` on the connector symbol but
  carries `LCD_RST`.** This is the board's version of the classic
  "the table lies" trap — the net is real, the pin name is not.

### RGB data-bus order

`esp_lcd` data index → GPIO → panel signal. Confirmed identically by
the schematic netlist and the vendor board profile:

| D0 | D1 | D2 | D3 | D4 | D5 | D6 | D7 | D8 | D9 | D10 | D11 | D12 | D13 | D14 | D15 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 14 | 38 | 18 | 17 | 10 | 39 | 0 | 45 | 48 | 47 | 21 | 1 | 2 | 42 | 41 | 40 |
| B3 | B4 | B5 | B6 | B7 | G2 | G3 | G4 | G5 | G6 | G7 | R3 | R4 | R5 | R6 | R7 |

Sync/clock: HSYNC = GPIO46, VSYNC = GPIO3, DE = GPIO5, PCLK = GPIO7,
DISP = **EXIO2, not a GPIO** (pass `disp_gpio_num = -1`).

### Timing (vendor board profile, 800×480)

```
pclk               16 MHz, pclk_active_neg = 1   (latched on falling edge)
hsync_pulse_width   4      hsync_back_porch   8      hsync_front_porch   8
vsync_pulse_width   4      vsync_back_porch   8      vsync_front_porch   8
```

Derived: H total = 820, V total = 500 → **39.0 Hz refresh**.

### Bandwidth — the board's central constraint

- Framebuffer = 800 × 480 × 2 = **768,000 bytes (750 KiB)**, must live in
  PSRAM (`MALLOC_CAP_SPIRAM`). The vendor LVGL port allocates **two** of
  them (1.5 MB of the 8 MB).
- Continuous PSRAM read for scanout ≈ **30 MB/s** at 39 Hz, and PSRAM
  bandwidth — not internal heap — is the scarce resource here (the
  opposite of rlcd42).
- **Bounce buffer**: vendor uses `width × 10` = 8000 px (16 KB) in
  internal SRAM. Tearing/"screen drift" on this class of board is the
  known symptom of starving the RGB DMA; Espressif's FAQ on RGB LCD
  screen drift applies.
### Measured on hardware (m13)

- **Refresh: 39.00 Hz**, against 39.02 predicted by the timing. The panel
  is configured exactly as intended.
- **CPU fill rate into PSRAM: 28.4 MB/s**, i.e. 38.8 whole framebuffers
  per second. Put against the 39 Hz refresh, that is the headline number
  for this board: **filling the entire framebuffer takes ~25.8 ms and a
  frame lasts 25.6 ms.** A full-screen redraw every frame consumes the
  whole write budget with nothing left for the application. Any Phase-2
  UI has to do partial updates; "redraw everything each frame" is not
  affordable here, and that constraint is the board's defining one.
- Internal-RAM cost of bounce buffers, out of ~340 KB free: 10 lines =
  32,000 bytes, 40 lines = 128,000 bytes.
- **Refresh rate is identical (39.01 Hz) with 0, 10 and 40 bounce lines**,
  which confirms it is useless as a starvation proxy — see the note in
  `display_rgb.h`. Tearing has to be judged by eye.

### Bounce buffers: bigger is worse, and 10 lines is a real optimum

Judged by eye on the panel (the only way — see above), at 16 MHz PCLK
with the animation writing the framebuffer flat out:

| Bounce lines | Internal RAM | Verdict |
|---|---|---|
| 0 | 0 | **unusable** — the DMA reads PSRAM directly and cannot keep up |
| 5 | 16,000 B | clean |
| 10 (vendor) | 32,000 B | clean |
| 20 | 64,000 B | bad |
| 30 | 96,000 B | **catastrophic** |
| 40 | 128,000 B | nearly as bad as 0 |

So the usable window is narrow — **5 to 10 lines** — with failure on both
sides of it: no buffer at all is unusable, and so is an oversized one.
This inverts the intuition, and the way the first sweep was framed ("four
times the vendor's") assumed more buffer meant more headroom. It does
not. The vendor's 10 is not an arbitrary default; it is the top of a
narrow plateau, and the cliff sits somewhere between 10 and 20.

**Use 10 lines** — the proven vendor value, at the top of the window.
**5 also works** and buys back 16,000 bytes of internal RAM, which is
worth remembering once WiFi and BLE are competing for it.

**Caveat on all of the above:** the sweep ran under a deliberately
pathological load — the animation rewrites the entire framebuffer
continuously, so the application is contending for PSRAM bandwidth as
hard as it possibly can. A real UI doing partial updates will stress it
far less and the window will very likely be wider. Do not treat these
edges as hard limits; re-measure under the actual Phase-2 load.

**Why is a hypothesis, not a measurement:** the refill is a copy out of
PSRAM performed in ISR context, and it competes with the application's
own PSRAM writes. A larger buffer makes each refill a longer
uninterrupted burst rather than more headroom, and `bb_invalidate_cache`
has a correspondingly larger region to invalidate each time. Neither
effect was isolated.

Also confirmed visually: the colour bars come out in the right order
(white, yellow, cyan, green, magenta, red, blue, black over a black-to-
white ramp), so the **16-line RGB565 data mapping in `board_pins.h` is
verified end to end** — schematic, vendor board profile and glass all
agree.

### The 120 MHz recipe is not available under this toolchain

The prebuilt `qio_opi` Arduino libraries are compiled with
`CONFIG_SPIRAM_MODE_OCT=1` and `CONFIG_SPIRAM_SPEED_80M=1`, and PSRAM
speed is baked into them — so the wiki's `CONFIG_SPIRAM_SPEED_120M`
recipe cannot be applied without building a custom SDK. Likewise
`CONFIG_SPIRAM_FETCH_INSTRUCTIONS` and `CONFIG_SPIRAM_RODATA` are **off**,
so code and rodata stay in flash; when the flash cache is disabled (an
NVS commit, an OTA write) the RGB DMA can glitch. The mitigation that
*is* compiled in is `CONFIG_LCD_RGB_RESTART_IN_VSYNC=1`, which restarts
the transfer at the next VSYNC so a glitch self-heals instead of leaving
the image permanently shifted.

Our tuning levers are therefore only: pixel clock, bounce-buffer size,
and framebuffer count.

> **Later state (note added 2026-12-28, read from the code).** This section describes the
**prebuilt** core, which the environments up to `m26` still use. The
product environments (`m27_ui` and everything extending it) rebuild the
libraries with `custom_sdkconfig`: `CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y`,
`CONFIG_SPIRAM_RODATA=y`, `CONFIG_LCD_RGB_RESTART_IN_VSYNC=n`,
`CONFIG_LCD_RGB_ISR_IRAM_SAFE=y` and mbedTLS in PSRAM. PSRAM speed was
not changed and is still 80 MHz. See "The toolchain change, done:
HybridCompile" and "Closed (23:09)".

- The wiki's recommended build config for frame rate:
  `CONFIG_SPIRAM_MODE_OCT=y`, `CONFIG_SPIRAM_SPEED_120M=y` (needs
  `CONFIG_IDF_EXPERIMENTAL_FEATURES=y`) with flash at 120 MHz to match,
  plus `CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y` and
  `CONFIG_SPIRAM_RODATA=y`. The shipped examples are more conservative
  (80 MHz PSRAM + flash). Start at 80 MHz, raise it only with a
  measured reason.

### Backlight

**On/off only.** EXIO2 drives both the panel `DISP` pin and the `CTRL`
pin of U2 (AP3032KTR-G1 boost LED driver). Because EXIO2 is an I2C
expander bit, PWM dimming is not practical — the vendor library
classifies this board's backlight as
`ESP_PANEL_BACKLIGHT_TYPE_SWITCH_EXPANDER`, active high. Treat "dim the
screen" as unavailable unless we later drive it some other way.

Read off the drawing (2026-09-06), because the question "where is the
backlight GPIO?" has no GPIO for an answer:

- **No MCU pin touches U2.** Its `CTRL` (pin 4) is on the `DISP` net,
  which is CH422G IO2 — the same line as the panel's DISP input. The
  boost runs from 5 V through L1 (10 µH) and I1 (1N5819) to `VLED+`;
  the LED current is set by the `FB` sense resistor R8 (3.3 Ω) on
  `VLED−`.
- **R2 (4.7 K) pulls `CTRL` up to 5 V; R3 (pull-down) is not fitted.**
  So when the expander floats the line — before any firmware runs, and
  during every `IO_OE` flip — the backlight is *on*. That is the
  hardware behind m12's "backlight already ON at power-on" and the
  1.5 ms flash per `readPins()`.
- **The only dimming hook is unpopulated hardware:** R7 (68 K, NC) into
  `FB`, with R11 (10 K) and C11 (1 µF) from two test pads — an analog
  injection point that would shift the current setpoint. A modification
  with a soldering iron, not a firmware option. `CTRL` itself could take
  a PWM on a real GPIO, but it is behind an I2C expander and shares the
  net with DISP, so a PWM there would blank the panel as it dimmed.

---

## Touch — GT911, capacitive, 5-point

- **GT911**, I2C, on the shared bus, **address 0x5D**.
- INT = **GPIO4** (real GPIO, active low). RST = **EXIO1** (expander).
- The controller sits on the touch-panel FPC (header **H1**), not on
  the main board — so the schematic shows only the 8-pin header:
  GND / CTP_RST / 3V3 / GND / CTP_IRQ / SDA / SCL / GND.
- **The address is latched from the INT level while RST is released.**
  The vendor reset sequence (from `waveshare_rgb_lcd_port.c`) is:

  1. CH422G: set mode 0x01 (IO_OE = 1, outputs enabled)
  2. CH422G: write IO = `0x2C` → CTP_RST **low**, DISP high, LCD_RST high
  3. wait 100 ms
  4. drive **GPIO4 low** (INT low → selects address 0x5D)
  5. wait 100 ms
  6. CH422G: write IO = `0x2E` → CTP_RST **high** (release)
  7. wait 200 ms

  Getting steps 4–6 in the wrong order gives you a GT911 at 0x14
  instead, or nothing.

### Measured on hardware (m14)

```
product "911", firmware 0x1060, vendor 0x00
reported resolution 800x480   (exactly the panel — no scaling needed)
```

**Orientation confirmed by touching the glass, not inferred:** the four
corners give `swap_xy = 0, mirror_x = 0, mirror_y = 0`, matching the
vendor board profile. Moving right along the top edge moved the reported
x by +638 and y by only +9; moving down the left edge moved y by +330 and
x by +7. So touch and display axes agree and **no coordinate transform is
needed**.

Corner readings, against the centres of the 140 px targets that were
actually aimed at:

| Corner | aimed at | reported |
|---|---|---|
| top-left | (70, 70) | (81, 74) |
| top-right | (729, 70) | (719, 83) |
| bottom-right | (729, 409) | (725, 423) |
| bottom-left | (70, 409) | (88, 404) |

Worst deviation ≈ 18 px, and that figure *includes* how well a fingertip
hit a 140 px square — it is an upper bound on the controller's error, not
a measurement of it. There is no sign of a scaling error.

---

## IO expander — CH422G (U11)

This is the single most important thing to get right on this board:
**four of the display/touch/SD control lines and both isolated inputs
are only reachable over I2C.** Bring this driver up first.

### It has no I2C device address — the address byte *is* the command

From the CH422G datasheet §6 and confirmed by both vendor drivers. Each
transaction is a 1-byte write (or read) to one of four fixed 7-bit
addresses:

| 7-bit addr | Datasheet byte 1 | Command | Payload |
|---|---|---|---|
| **0x24** | 0x48 | Set system parameter | `[SLEEP]00[OD_EN]0[A_SCAN]0[IO_OE]` |
| **0x23** | 0x46 | Write OC3–OC0 outputs | `0000 dddd` |
| **0x38** | 0x70 | Write IO7–IO0 outputs | `dddd dddd` |
| **0x26** | 0x4D | Read IO7–IO0 pin state | *(read)* — returns 1 byte |

System-parameter bits: `IO_OE` = 1 enables the IO7–IO0 output drivers;
`OD_EN` = 1 makes OC3–OC0 open-drain; `A_SCAN` must stay 0 (1 switches
the chip into LED-nixie scan mode); `SLEEP` = 1 sleeps the chip. All
default to 0 at power-on, i.e. **IO7–IO0 come up as inputs**.

Normal operating value: write `0x01` to 0x24 (IO_OE = 1, everything
else 0), then drive lines by writing a byte to 0x38.

### The gotcha: IO direction is global, not per-pin

`IO_OE` controls **all eight IO pins at once**. There is no per-pin
direction register. Consequences:

- To read **DI0/DI1** (EXIO0/EXIO5) you must clear `IO_OE`, which
  simultaneously tri-states **CTP_RST, DISP/backlight, LCD_RST and
  SD_CS**. The vendor's own `CH422G_io_input()` does exactly that, and
  Espressif's port exposes it honestly as
  `set_all_input()` / `set_all_output()`.
- So polling the isolated inputs is not free: each poll drops the
  backlight-enable and SD chip-select lines for the duration. Whether
  the 100 Ω series resistors and the panel's own input pull behaviour
  make that harmless has **not been measured** — treat "read DI while
  the display is running" as an open risk, and design the driver so the
  cost is explicit (a deliberate `readInputs()` call, not a background
  poll).
- The datasheet notes a **≥1 ms settle delay** after switching
  direction before the read is valid; the vendor example uses exactly
  that.

### What the board looks like at power-on (m12, measured)

Captured on a genuine power-on: the read command returns **0xFF**. Since
`IO_OE` defaults to 0, that is the *pin state*, not an output register —
so before a single instruction of firmware runs, every expander line
floats high:

| Line | At power-on | Consequence |
|---|---|---|
| EXIO1 CTP_RST | high | GT911 is **not** held in reset from cold |
| EXIO3 LCD_RST | high | panel is **not** held in reset from cold |
| EXIO2 DISP | high | **the backlight is already ON**, and the panel is enabled, before any firmware runs |
| EXIO4 SD_CS | high | deasserted, which is the safe state |

The backlight one matters for m13: the panel is enabled with no valid
framebuffer behind it from the moment power arrives, which is the usual
cause of a white or noise flash at boot. `ch422g::begin()` therefore
drives DISP **low**, and the display driver should only raise it once
the framebuffer holds something worth showing.

This also confirms the datasheet's stated power-on defaults (IO_OE = 0,
IO7–IO0 as inputs) rather than taking them on trust.

### The direction flip, measured (m12)

The window is **~1.5 ms** for the driver's `readPins()`, worst case
1.84 ms across 20 rounds. It is dominated by the mandatory 1 ms settle,
so it cannot be optimised away — only avoided.

While `IO_OE` is clear, the read returns **0xFF**: every one of the eight
IO pins floats *high*, not low. That single fact decides which lines are
harmed and which are not:

| Line | Floats to | Consequence |
|---|---|---|
| EXIO1 CTP_RST | high | **Harmless.** The GT911 stays out of reset — measured reachable on the bus 20/20 times *during* the flip as well as after. |
| EXIO3 LCD_RST | high | **Harmless.** The panel stays out of reset. |
| EXIO2 DISP | high | **The backlight switches ON** for the duration. With the backlight otherwise off, every `readPins()` is a ~1.5 ms flash. |
| EXIO4 SD_CS | high | **Deasserted.** Confirmed harmful in m16: a single `readPins()` during card I/O fails the transfer with `EIO`, and the card then stays broken until it is remounted. |

So polling the isolated inputs is cheap for touch and the panel, visible
on the backlight, and unsafe around the SD card.

### Where A_SCAN and OD_EN live is still unsettled

The datasheet's bit string is `[SLEEP]00[OD_EN]0[A_SCAN]0[IO_OE]`, and its
own worked examples agree with it (`0x11` = "IO out, OC open-drain",
`0x05` = "enable scan") — putting A_SCAN at 0x04 and OD_EN at 0x10. Both
the Waveshare and the Espressif drivers instead use A_SCAN = 0x02 and
OD_EN = 0x04. All three agree only that **IO_OE is bit 0**.

m12 tried to settle it by seeing which candidate bit disturbs the IO
readback — A_SCAN should, because it stops the pins reflecting the output
register, while OD_EN only changes the OC output stage. **Both did**
(readback went to 0x00 either way), so the test does not discriminate and
neither bit behaves like a pure OD_EN. Inconclusive.

It does not matter for this board: nothing here needs the LED-scan mode,
and the OC pins drive optocoupler LEDs perfectly well as push-pull. So
`ioexp_ch422g` deliberately exposes **only `MODE_IO_OE`**. Do not guess
at the other two — on the datasheet's layout, writing 0x04 meaning
"open drain" would instead enable A_SCAN and take the chip out of
IO-expander mode.

### It keeps its state across an MCU reset

Measured in m11. The CH422G has its own supply and **no reset line from the
MCU**, so a soft reset, a reflash or a `esp_restart()` leaves its output
register exactly as the previous firmware set it. After reflashing a firmware
that had written `0x2E`, the first read on the next boot still returns `0x2E`.

Consequences for the driver: never assume the power-on defaults (IO_OE = 0,
outputs low) after a reset — read the register, or write a known state during
init before relying on any line. It also means the display backlight and the
GT911 stay in whatever state the last run left, which is why a scan that looks
"cold" may not be.

### A bug to not copy

The vendor's `CH422G_od_output()` writes `CH422G_Mode_OD_EN & 0x00`,
which is plain `0` — so it clears `IO_OE` as a side effect and drops
every IO output every time you touch a DO pin. Espressif's
`esp_io_expander_ch422g.c` keeps a shadow of the mode register and does
this correctly; follow that one.

---

## I2C bus — shared, and heavily squatted

One bus, **SDA = GPIO8, SCL = GPIO9**, 400 kHz, 4.7 K pull-ups
(R100/R101) to 3V3. Four masters' worth of traffic on it:

| Address | Device |
|---|---|
| 0x20–0x27, 0x30–0x3F | **CH422G** (it answers across both ranges) |
| 0x51 | **PCF85063A** RTC |
| 0x5D | **GT911** touch |

The CH422G's command-as-address scheme means it occupies 24 addresses.
The external I2C header must not carry anything in those ranges.

**Wrap the bus in a mutex from day one** — display bring-up, touch
polling and the RTC all share it, as the sibling project learned.

### External I2C header is level-shifted

Terminal-block `P1` pins 5–6 (`D_SDA`/`D_SCL`) reach the outside world through
**M1 (NDC7002N)**, a dual-MOSFET level shifter, and run at `I2C_VCC`.
`I2C_VCC` is selected by the 3-pin jumper **H8**: 3V3 or 5V. The MCU
side always stays at 3V3.

---

## RTC — PCF85063A (U3)

- I2C address **0x51**, on the shared bus. INT → **GPIO6**.
- 32.768 kHz crystal Y1 with 22 pF loading caps.
- **Battery-backed by a CR927 coin cell, `BAT1`.** VDD (pin 10) is
  Schottky-OR'd from two sources: **D15** from `3V3`, and **D16** from
  `V_BAT`, the coin cell. Whichever is higher wins, so the RTC runs off
  3V3 while the board is powered and off the cell when it is not.
  The cell reaches **nothing but the RTC** — D16's cathode goes only to
  U3 pin 10 and C93.
- **`BAT1` and `J5` are different batteries, and so are `V_BAT` and
  `VBAT`.** This is the single easiest thing to get wrong on this board,
  and an earlier revision of this document did get it wrong:

  | Designator | Net | Part | Powers |
  |---|---|---|---|
  | **`BAT1`** | `V_BAT` | **CR927 coin cell**, holder on the PCB | the RTC alone, via D16 |
  | **`J5`** | `VBAT` | **LiPo**, MX1.25 connector, switched by SW1 | the whole board, via the CS8501 |

  One underscore separates the two nets. They are drawn on different
  sheets — `BAT1` on the RTC block, `J5` in the Battery block — and they
  never meet.
- **`D22` + `R80` cannot charge the cell, which is why a primary CR927 is
  the right part.** `3V3` feeds D22 (1N4148WS, anode to 3V3) into R80
  (1 K) and on to `V_BAT`. After the diode drop that path can only pull
  `V_BAT` to about **2.7 V**, which is *below* a CR927's ~3.0 V terminal
  voltage — so with a cell fitted D22 is reverse-biased and no current
  flows into it. There is no trickle charger here and no hazard in
  fitting a non-rechargeable cell. With the holder empty, the same path
  simply keeps `V_BAT` at a defined level instead of floating.

**How this was settled, because the method matters.** The netlist
annotation layer produced nonsense for these nets — the tokenizer glues
labels to pins and the extracted groups merged unrelated rails, which is
what led to reading `BAT1` as the LiPo connector in the first place.
What settled it was **rendering the schematic page and looking at it**:
`pdftoppm -r 400`, crop the RTC and Battery blocks, read the symbols.
When the netlist extraction and the rendered symbols disagree, the
rendered symbols win — they are what the drawing actually says.
- `CLKOE` is unconnected — no clock output in use.
- This part was *not* in the pre-Phase-0 component list. It is real: it
  has a footprint, a crystal, decoupling and a published I2C address.

### Measured on hardware (m15)

- Answers at 0x51, keeps time, and **ticks at one second per second**
  (4 s measured over a 4 s wait). A round-trip that only checks what it
  reads back would pass on a stopped clock, so this is checked
  separately.
- **BCD round-trip is exact and the chip is in 24-hour mode.** The test
  writes hour 13 deliberately: it cannot be represented in 12-hour mode,
  so surviving the round-trip proves the mode as well as the encoding.
- The battery-backed RAM byte at register 0x03 works and is a convenient
  "has this board kept power" marker.

**The battery backup is NOT in effect on this board as tested.** Across a
real power cut, all four independent signals agreed:

```
reset       : POWER-ON
time        : 2000-01-01 00:00:00   (the chip's reset default)
OS flag     : SET                    (the oscillator stopped)
RTC RAM     : 0x00                   (our marker gone)
MCU RTC RAM : lost
```

So either no cell is fitted or SW1 is off — the two are indistinguishable
from software, and both give the same result. The backup circuit itself
(D15/D16) is not disproved; it simply has nothing to draw from.

**This is consistent with an empty CR927 holder.** m15 measured that no
backup is in effect; the holder existing does not contradict that, it
explains it. The user confirms neither a coin cell nor a LiPo is fitted.

> **Later state (2026-09-09).** A CR927 has since been fitted and the
> backup proven across a 39.5 s power cut — see "The coin cell, fitted
> and proven". The m15 result above stands for the board as it was then.
> The firmware still does not *depend* on the cell: `time_sync` believes
> the RTC only with the OS flag clear and a date after 2020-09-13, and
> the nonce never comes from the RTC.

**Consequence for Phase 2:** the RTC cannot be relied on to hold time
across a power cycle as the board currently stands. Either fit a cell, or
set the clock from the network at boot and treat a set OS flag as "time
unknown" — which is precisely why the driver surfaces that flag. Phase 2
takes the second route and must not depend on any backup at all; see the
nonce section.

**The OS flag matters and the vendor driver ignores it.** Bit 7 of the
seconds register is set whenever the oscillator has stopped — exactly
what a power loss without backup does. The chip then reports a plausible
looking but meaningless time with no error of any kind. Our driver reads
it and never clears it implicitly; only writing the time clears it, which
is the one moment the time is known good.

Century convention: the chip stores two year digits and takes no view on
the century. This driver maps them to **2000+**; the vendor driver uses
1970+. Either is arbitrary, but they are incompatible, so the choice is
recorded here.

---

## Storage — microSD (SD1), SPI

- **SPI, 1-bit.** The socket's D1 and D2 pins are unconnected, so
  4-bit SDIO is not an option.
- MOSI = GPIO11 (→ CMD), SCK = GPIO12 (→ CLK), MISO = GPIO13 (→ D0),
  each through a 0 Ω link (R105–R108) with a 10 K pull-up to 3V3.
- **CS = EXIO4, not a GPIO.** The vendor driver sets
  `sdspi_device_config_t.gpio_cs = -1` and instead holds EXIO4 **low
  permanently** over I2C before mounting. That works because the card
  is the only device on this SPI bus — do the same rather than trying
  to toggle CS per transaction over I2C.
- The socket's card-detect pin is tied to GND: **no card-detect signal
  reaches the MCU.** Insertion/removal can only be discovered by
  attempting a transaction.

### Measured on hardware (m16, SanDisk SL08G 8 GB SDHC)

Every clock from 4 to 20 MHz passes three consecutive 128 KB
write/read/verify cycles, so **20 MHz — the top of the SDSPI range — is
reliable here**:

| Clock | Write | Read |
|---|---|---|
| 20 MHz | 908 KB/s | 601 KB/s |
| 16 MHz | 826 KB/s | 559 KB/s |
| 10 MHz | 607 KB/s | 474 KB/s |
| 4 MHz | 356 KB/s | 292 KB/s |

### The SD_CS hazard is real, and recovery needs a remount

m12 predicted that clearing `IO_OE` deasserts SD_CS mid-transaction.
Confirmed, and it is not a marginal race: **one single `readPins()` was
enough**. With a background task flipping direction every 5 ms, the very
first write failed with `EIO` — at a clock that had just passed 3/3
undisturbed, and which passed again at 901 KB/s straight afterwards.

The important operational detail: **the card does not recover on its
own.** Once a flip has broken a transfer, every subsequent write keeps
failing with `EIO` until the card is unmounted and remounted. So any code
that can flip the expander while the card is mounted needs either an
interlock or a remount-on-EIO recovery path.

*This tripped me up while measuring it.* An earlier run appeared to show
"fails at 20 MHz, works at 4 MHz", and I wrote that down as a signal
integrity problem. It was not: the 4 MHz retry also went through
`end()`/`begin()`, and it was **the remount** that fixed it, not the
lower clock. The sweep above remounts between every candidate, which is
why it shows all clocks clean.

---

## CAN — TJA1051T/3/1J (U12)

- ESP32-S3 **TWAI**: TX = **GPIO15**, RX = **GPIO16**.
- The **/3 variant**: `VCC` = 5 V, `VIO` = **3V3**, so the logic pins
  are natively 3.3 V — no level shifting needed and no over-voltage on
  the MCU.
- `S` (silent/standby, pin 8) is tied to GND through R96 (0 Ω): the
  transceiver is **permanently in normal mode**. There is no software
  standby control.
- 120 Ω termination (R61) is switched in by **SW2**, off by default.
- Bus on the 3.5 mm terminal P1 pins 7 (CANL) / 8 (CANH), with a
  SM24CANB-02HTG TVS.
- Vendor example runs 50 kbit/s with an accept-all filter; that is a
  demo choice, not a board constraint.

### Measured on hardware (m18, single node, termination OFF)

Self-reception loopback in no-acknowledgement mode, 12 frames per rate
mixing 11-bit and 29-bit ids and payloads of 0–8 bytes:

| Bit rate | Result |
|---|---|
| 125 kbit/s | 12/12 sent, 12 received, 0 mismatched |
| 250 kbit/s | 12/12 sent, 12 received, 0 mismatched |
| 500 kbit/s | **6/12 sent, 0 received**, bus_error 44448, arb_lost 44448 |
| 1 Mbit/s | **6/12 sent, 0 received**, bus_error 85699, arb_lost 85700 |

So the controller, the TJA1051 and the wiring all work — but only up to
250 kbit/s **as the board ships**. The prime suspect is that SW2 leaves
the 120 Ω termination (R61) switched out, and an unterminated bus rings
badly enough at 500 kbit/s to corrupt every frame. **Not yet confirmed**;
it needs a run with SW2's CAN terminator on.

The enormous error counts are a retry storm, not thousands of distinct
frames: the controller retransmits automatically on error, so a handful
of bad frames generates tens of thousands of bus-error events before the
transmit call times out.

**The negative control passed**, which is what makes the loopback
meaningful: switching to normal mode with no peer produces bus errors
rather than silent success, so the frames genuinely reach the wire and
the self-reception above was not a purely internal shortcut.

---

## RS485 — SP3485EN (U7), automatic direction

**This corrects the pre-Phase-0 assumption.** `CLAUDE.md` expected
DE/RE to be a CH422G bit. It is not — there is **no direction control
line at all, on any GPIO or expander bit**. The direction is generated
in hardware from the TX line:

```
GPIO44 (TX) ──[R68 100Ω]──> base of S1 (8050 NPN)
                              collector ──┬── DE (pin 3) ── RE (pin 2)   [tied together]
                                          └── 4.7 K (R67) pull-up to 3V3
DI (pin 4) ── GND        (permanently low)
```

TX high → S1 conducts → DE/RE low → **receive**. TX low → DE/RE pulled
high → **transmit**, and because DI is grounded the driver puts a
dominant 0 on the bus. Idle is held by the R63/R70 bias network. So the
bus mirrors TX with no firmware involvement.

**Firmware just opens a plain UART.** TX = GPIO44, RX = GPIO43, vendor
default 115200 8N1 on UART port 2. Do **not** use ESP-IDF's
`UART_MODE_RS485_HALF_DUPLEX` — there is nothing for it to drive.

Termination: 120 Ω (R15) switched by **SW2**, off by default. Bus on P1
pins 9/10 through PTC fuses F1/F2 and SMAJ12CA TVS.

### Measured on hardware (m17, single node)

The direction circuit behaves exactly as read off the schematic, and the
prediction was made falsifiable before testing:

- **RO rests HIGH.** TX idles high → S1 holds DE/RE low → the receiver is
  enabled and the bias network's idle bus reads as a 1.
- **Holding TX low leaves RO HIGH.** Driving the bus dominant does *not*
  make the board hear itself, which confirms RE is tied to DE and the
  receiver really is disabled while transmitting. Had RO gone low, the
  reading in this section would have been wrong.
- **A 17-byte UART transmit produced no echo**, consistent with the above.
  That is evidence about the wiring, not about the bus working.

### Two cautions

- **GPIO43/44 are the module's TXD0/RXD0 pins.** They are UART0's
  default pads. Logging must go over **native USB-CDC**
  (`ARDUINO_USB_CDC_ON_BOOT=1`), which we were doing anyway — but it
  means `Serial0`/UART0 is unusable for debug on this board, and the
  ROM bootloader's UART0 chatter goes out on the RS485 bus at boot.
- **The SP3485EN runs from 5 V**, so its `RO` output swings to ~5 V,
  and it drives GPIO43 directly (R64 is a 4.7 K pull-up to 3V3, not a
  series limiter). This exceeds the ESP32-S3's 3.6 V absolute maximum
  on paper. **Measure `RO` before relying on heavy RS485 traffic** —
  this is a schematic reading, not something observed to fail.

---

## Isolated digital IO

Opto-isolated, brought out on the 3.5 mm terminal P1:

- **DI0** (P1.15) / **DI1** (P1.16) → optocouplers T5/T6 (PC814) →
  **EXIO0 / EXIO5**, 4.7 K pull-ups to 3V3. Active low at the expander.
  Common return is `DI_COM` (P1.13), 3.6 K series (R73/R78).
- **DO0** (P1.11) / **DO1** (P1.12) → **OC0 / OC1** on the CH422G →
  optocouplers T1/T3 (PC817) → open-drain outputs `DOUT0`/`DOUT1`.
- Reading DI0/DI1 requires the global direction flip described in the
  CH422G section.

### Measured on hardware (m19, DOUT0→DIN0 and DOUT1→DIN1 bridged)

With the two channels looped back on the terminal block (P1 11→15 and
12→16), sweeping both outputs gives a clean diagonal:

| DO0 | DO1 | raw pins | DI0 | DI1 |
|---|---|---|---|---|
| 0 | 0 | 0xde | 0 | 0 |
| 0 | 1 | 0xfe | 0 | 1 |
| 1 | 0 | 0xdf | 1 | 0 |
| 1 | 1 | 0xff | 1 | 1 |

- Both channels read **active HIGH at the expander** when their output is
  asserted, idle low.
- **The channels are independent** — driving one output never moved the
  other input. A single fitted bridge, or a short between the two, would
  still have produced a table that "responds", so this was checked
  explicitly.
- Both work simultaneously.

**Careful with that polarity.** It is the polarity of the *loopback*: the
composition of our own output stage and our own input stage. Asserting an
output pulls DIN toward the output's return, and an external dry contact
between DIN and the same return ought to do the same thing — but that has
not been tested, and nothing here establishes what an externally *driven*
input produces. Verify before wiring real field signals.

Also measured: one input read costs a **1325 µs** direction flip, which
matches the m12 figure and carries the same SD hazard.

---

## External terminal block P1 (3.5 mm, 16 way)

Everything the board exposes to the outside world except USB, the SD
slot and the `H8` I2C-voltage jumper:

| 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|
| VIN | GND | I2C_VCC | GND | D_SDA | D_SCL | CANL | CANH |

| 9 | 10 | 11 | 12 | 13 | 14 | 15 | 16 |
|---|---|---|---|---|---|---|---|
| RS485 B | RS485 A | DOUT0 | DOUT1 | DI_COM | GND | DIN0 | DIN1 |

RS485 A/B reach the terminal through PTC fuses F2/F1.

---

## Power

- **USB-C** (`Type_C1`) supplies `VBUS`; 5.1 K CC resistors, no PD.
- **U1 SY8293FCC** buck → 5 V rail; **U8 SGM2212-3.3** LDO → 3V3.
- **Battery**: MX1.25 connector **`J5`** on net `VBAT`, single 3.7 V Li
  cell, switched by SW1. (Not `BAT1` — that is the RTC coin cell on the
  separate net `V_BAT`; see the RTC section.)
  **U4 CS8501** charge + boost. `PROG` = R45 1.2 K → **580 mA charge
  current** (the sheet lists 5 K/160 mA, 1.2 K/580 mA, 0.75 K/900 mA,
  0.68 K/1000 mA). Wiki advises a cell under 2000 mAh, single cell only.
- **SW1** is the battery power switch. The schematic's note beside it is
  a **current-budget** warning, not a power-sequencing one: *"The screen
  itself consumes close to 550 mA. Low output (<500 mA) computer USB.
  When connecting to a computer for debugging, you need to turn the
  battery switch to PWR OFF."* The screen alone is near the limit of a
  500 mA host port, and the 580 mA charge current on top of it will
  exceed it — so charging is switched off while debugging, so the host
  only has to feed the board.
- **LED1 (CHRG) / LED2 (DONE)** are driven directly by the CS8501.

### No battery telemetry

There is **no battery-voltage ADC divider and no charge-status GPIO**.
Charge state is visible only on the two LEDs. Any Phase-2 feature that
wants battery percentage has no hardware to read it. (This follows from
the GPIO map being fully allocated with no sense line, confirmed by the
netlist.)

---

## Buttons and strapping

- **K1 = RESET** (pulls `EN` low), **K2 = BOOT** (pulls GPIO0 low).
  Note GPIO0 is also the panel's **G3** line — holding BOOT while
  running corrupts one green bit.
- Strapping resistors (schematic block "Strapping Pins"):

  | Pin | Pull-up | Pull-down | Result |
  |---|---|---|---|
  | GPIO0  | R87 10 K | R91 NC | pulled **high** (normal boot) |
  | GPIO3  | R88 NC | R92 NC | **floating** |
  | GPIO45 | R89 NC | R93 10 K | pulled **low** (VDD_SPI = 3.3 V) |
  | GPIO46 | R90 NC | R94 10 K | pulled **low** |

- Both pulled-down strapping pins (45, 46) are display lines (G4,
  HSYNC). They are MCU outputs after boot, so this is benign, but any
  attempt to repurpose them must respect the boot levels.

---

## Corrections to the Phase-0 starting assumptions

Recorded because `CLAUDE.md` listed these as "expect, but confirm"
(it did until 2026-12-28; it now states the verified facts instead):

| Assumed before Phase 0 | Actually |
|---|---|
| RS485 DE/RE is probably a CH422G bit | **No direction line exists** — hardware auto-direction from TX |
| CH422G fronts "LCD reset, backlight, touch reset, RS485 DE/RE, CAN enable, SD CS, interface enables" | Only **CTP_RST, DISP/backlight, LCD_RST, SD_CS** plus the two isolated inputs. CAN has no enable line; RS485 has none |
| Panel driver IC to be identified | **ST7262**, RGB-only, no control channel |
| Touch controller to be identified | **GT911** at 0x5D, INT on a real GPIO |
| Possibly an RTC on the shared bus | **Yes — PCF85063A at 0x51, battery-backed.** Not in the original component list |
| Backlight probably behind the expander | Yes, and it is **on/off only**, sharing one bit with the panel DISP pin |
| Battery-voltage ADC sense line to identify | **There is none** |
| Shared I2C bus | Confirmed, and the CH422G squats on 24 addresses |

---

## Known differences from the sibling `waveshare_rlcd42`

Recorded so nobody reaches for the wrong driver. **Do not port these
from the sibling repo:**

| rlcd42 (sibling) | this board (4.3B) |
|---|---|
| ST7305 reflective mono SPI LCD | **ST7262** IPS colour, parallel RGB |
| 2×4-block non-raster framebuffer, partial-refresh LUT | linear RGB565 framebuffer in PSRAM |
| custom bit-banged/SPI display driver | `esp_lcd` RGB panel |
| no touch | GT911 capacitive touch (I2C + INT) |
| ES8311 + ES7210 audio, TDM mics | **no audio codec** |
| battery PMIC with fuel gauge | CS8501 charge/boost, **no telemetry at all** |
| PWR button not a GPIO (single gotcha) | **CH422G fronts 6 lines** (systemic) |
| scarce resource = internal heap (BLE) | scarce resource = **PSRAM bandwidth** (RGB) |
| UART0 free for logging | **UART0 pads are the RS485 port** — USB-CDC only |

Shared: ESP32-S3-WROOM-1-N16R8, 16 MB/8 MB memory, native USB-CDC,
microSD, the toolchain, and the working method.

---

## Still unverified — needs the board

Four things a document cannot settle. All are cheap checks during
Phase 1 milestones m11–m13, and none blocks writing the drivers:

1. ~~**The live I2C address map.**~~ **Settled in m11** — see the milestone
   below. One low-value tail remains: whether the GT911 is addressable
   from a true power-on without the reset sequence. It does not change
   any driver — the reset sequence is mandatory regardless, because the
   address is latched from INT at reset — so this is curiosity, not a
   blocker. m12's power-on capture makes it very likely the answer is
   "yes": CTP_RST floats high from cold, so the GT911 is never held in
   reset. But which address it latches with GPIO4 undriven was not
   measured, which is exactly why the sequence stays mandatory.
2. ~~**What actually happens while `IO_OE` is cleared.**~~ **Measured in
   m12** — all four lines float *high*, so the touch controller and the
   panel are unharmed, but the backlight flashes on and SD_CS deasserts.
   See "The direction flip, measured" below.
3. **The SP3485EN `RO` level on GPIO43.** Scope or meter it. (m17)
4. ~~**Whether 16 MHz PCLK with a 10-line bounce buffer is tear-free.**~~
   **Settled in m13: yes.** The usable bounce window is 5–10 lines and
   10 is clean; see "Bounce buffers" above. The 120 MHz PSRAM config
   turned out not to be reachable from this toolchain at all, and is not
   needed.

---

## Phase 1 — Driver bring-up  **[all ten milestones done]**

Every peripheral has a driver and every driver has been exercised on the
board. Three things remain blocked on hardware rather than on code, and
each is recorded at its milestone: the RS485 `RO` voltage needs a meter,
a real RS485 bus test needs a peer, and CAN above 250 kbit/s needs the
termination switch flipped.

**Goal:** working, individually-verified drivers for every peripheral,
no application logic. Each milestone gets its own minimal test firmware
(serial-output verification over USB-CDC) selected by a per-milestone
PlatformIO env, mirroring the vendor's numbered examples.

### Module layout

```
src/
  board_pins.h              generated from the GPIO map above
  drivers/
    i2c_bus.h/.cpp          shared bus init + mutex-guarded transactions
    ioexp_ch422g.h/.cpp     CH422G — FIRST; four other drivers depend on it
    display_rgb.h/.cpp      esp_lcd RGB panel, PSRAM framebuffer
    touch_gt911.h/.cpp      depends on ch422g (reset) + gpio4 (int/addr latch)
    rtc_pcf85063.h/.cpp
    sdcard.h/.cpp           depends on ch422g (CS held low)
    can_twai.h/.cpp
    rs485.h/.cpp            plain UART — no direction control
    iso_io.h/.cpp           DI0/DI1 + DO0/DO1 via ch422g
```

`ioexp_ch422g` comes first: display, touch, SD and the isolated IO all
need it. `i2c_bus` is mutex-guarded from day one — four devices share
it.

The CH422G driver must expose the global-direction cost honestly:
a shadow of the mode and output bytes, `writeOutputs()` and an explicit
`readInputs()` that documents what it tri-states and restores.

> **Later state (note added 2026-12-28, read from the code).** The layout above was the
plan. What exists in `src/` today:

```
src/
  board_pins.h
  drivers/
    i2c_bus          ioexp_ch422g     display_rgb      touch_gt911
    rtc_pcf85063     sdcard           can_twai         rs485
    lvgl_port        LVGL display + touch binding            (m20)
    net_wifi         station-mode association                (m21)
    config_store     kraken.conf / alarms.conf parser        (m22)
    time_sync        RTC seed, SNTP, display time zone       (m23)
    nonce            NVS high-water-mark nonce               (m23)
    kraken_rest      REST signature, GetWebSocketsToken      (m24)
  app/                                                       (m27 onward)
    net_task  market  account  history  alarms  ui  boot
  tests/mXX_*/main.cpp
```

**There is no `iso_io` module.** m19 and the alarms drive DO0/DO1 with
`ch422g::setOcBit()` and read DI0/DI1 with `ch422g::readPins()`
directly. The expander's functions are named `writeIo()` / `setIoBit()`,
`writeOc()` / `setOcBit()` and `readPins()`, not `writeOutputs()` /
`readInputs()`.

### Milestone order

1. **m10** — skeleton: boot, USB-CDC log, PSRAM reports full 8 MB.
    **Done, verified on hardware 2026-09-05.** Measured on the board:

    ```
    chip     : ESP32-S3 rev 2, 2 cores @ 240 MHz, IDF v5.5.5
    flash    : 16777216 bytes
    psram    : 8388608 bytes total, largest free block 8257524
    psram rw : 768000-byte framebuffer written and read back clean
    int heap : 344848 free, 286708 largest block
    ```

    So the full 8 MB of octal PSRAM is present and writable, and a
    framebuffer-sized block allocates in one piece with room for the
    vendor's second buffer. USB-CDC logging works with no UART bridge.
    Note the reset reason after a flash is `USB peripheral`
    (`rst:0x15 USB_UART_CHIP_RESET`) — normal, not a fault.
2. **m11** — I2C scan: confirm all addresses against the map above.
    **Done, verified on hardware 2026-09-05.** Every address in the map
    answers, and the wiki's alias claim is exactly right:

    ```
         0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f
    20: B  B  B  B  B  B  B  B  -- -- -- -- -- -- -- --
    30: B  B  B  B  B  B  B  B  B  B  B  B  B  B  B  B
    50: -- B  -- -- -- -- -- -- -- -- -- -- -- B  -- --
    ```

    `B` = ACKed both a write probe and a read probe. So: CH422G on all
    8 of 0x20–0x27 and all 16 of 0x30–0x3F, RTC at 0x51, GT911 at
    **0x5D** (nothing at 0x14, so the address latch went the right way).
    Nothing else is on the bus.

    Two things the scan taught us that the datasheet did not:

    - **The CH422G aliases are not direction-specific.** Its four
      documented commands are a write (0x24/0x23/0x38) or a read (0x26),
      but every alias ACKs in *both* directions. The address decode is
      just a range match; the direction only decides what the byte means.
    - **The expander retains state across an MCU reset** — see the
      CH422G section. This is why the "as-found" pass and the post-reset
      pass came out identical.

    ### Getting a true power-on is awkward on this board

    Two things conspire, and both cost time before they were understood:

    - ~~Replugging USB does not reliably power the board down.~~
      **Withdrawn.** This was a guess at the time — a fitted cell holding
      the rails up through the CS8501 — and m15 disproved it: across a
      power cut the RTC lost everything, so no cell is in circuit. The
      board does power down when USB is pulled. The real cause of the
      missing power-on reset was the second point below, on its own.
    - Even on a real power-up, the host's `cdc_acm` asserts DTR/RTS as
      soon as it enumerates, and the USB-Serial-JTAG peripheral turns
      that into a chip reset. So `esp_reset_reason()` reads
      `ESP_RST_USB` by the time a terminal can attach, and the power-on
      boot's output is already gone.

    m11 therefore stashes its power-on findings in `RTC_NOINIT_ATTR`
    memory, whose lifetime is exactly right: it survives a reset but not
    a loss of power. A cold boot records the answer; every warm boot
    afterwards reports it. Reuse this trick for any later milestone that
    needs to observe power-on state.

    ### Attaching a serial monitor resets the board — clear HUPCL

    Setting `dtr = False` / `rts = False` before opening the port is
    **not enough on Linux**. The kernel still asserts DTR when the tty is
    opened, and the USB-Serial-JTAG turns that into a chip reset — every
    attach reboots the board mid-run. During m14 this looked exactly like
    the firmware freezing.

    The fix is to clear HUPCL on the port first:

    ```sh
    stty -F /dev/ttyACM0 raw 115200 -hupcl -crtscts -echo min 0 time 10
    cat /dev/ttyACM0        # attaches without resetting
    ```

    Verified: with HUPCL cleared, repeated attaches produce no ROM
    banner. This is the concrete form of the DTR/RTS warning in
    `CLAUDE.md`. A corollary for test firmware: **print results
    periodically rather than only once at boot**, so a report is never
    lost to a reset or a late attach.
3. **m12** — CH422G: toggle each bit, confirm against the signal map;
    measure the direction-flip side effects.
    **Done, verified on hardware 2026-09-05.**

    - **EXIO1 = CTP_RST proven, not inferred.** Most expander lines are
      invisible to software, but this one is not: the GT911 sits on the
      I2C bus, so driving EXIO1 low must silence it. Measured: present
      → **absent** → present again. That is a direct test of the bit
      mapping.
    - Direction-flip cost measured — see the table above.
    - `readPins()` returns 0xFF with nothing wired to the terminal
      block, i.e. both isolated inputs read high, as their 4.7 K
      pull-ups and idle optocouplers predict.
    - The retention finding from m11 reconfirmed: the as-found register
      is exactly what the previous run left (`0x1a`).
    - A_SCAN/OD_EN bit positions: still unsettled, see above.
    - **EXIO2 = DISP/backlight confirmed visually** — the six-step blink
      was observed on the panel. This is the only confirmation EXIO2 can
      have, since it has no software-visible effect.
    - The board's true power-on state was captured — see above.
    - **Still not verified:** EXIO3 (LCD_RST) has no observable effect
      at all, because the ST7262 has no control channel; EXIO4 (SD_CS)
      waits for m16; OC0/OC1 only got an ACK, since confirming they
      switch needs DOUT0/DOUT1 wired back to DIN0/DIN1 on the terminal
      block (m19).

    The driver's `INITIAL_IO` drives **DI0 and DI1 low**, unlike the
    vendor's `0x2C`/`0x2E` which drive DI1 high. Both are inputs in
    hardware, fed by optocouplers with 4.7 K pull-ups; driving them high
    fights a conducting optocoupler through only the 100 Ω series
    resistor, driving them low never does.
4. **m13** — RGB display: colour bars, then tune bounce buffer / PSRAM
    speed until tear-free.
    **Done, verified on hardware 2026-09-05.** Panel scans at 39.00 Hz
    against 39.02 predicted, colour bars render in the right order, and
    the CPU fill rate is 28.4 MB/s. The bounce-buffer window was mapped
    by eye across six settings and is 5–10 lines; the driver defaults to
    the vendor's 10. See "Measured on hardware" and "Bounce buffers"
    above. The sweep still runs on every boot so it can be re-measured
    under a real workload later.

    **Not verified:** anything about long-term stability. The glitch that
    `CONFIG_LCD_RGB_RESTART_IN_VSYNC` exists to recover from happens when
    the flash cache is disabled, which this test never provokes — no NVS
    commit, no OTA write. Expect to meet it in Phase 2.
5. **m14** — touch: reset sequence, address latch, raw then mapped points.
    **Done, verified on hardware 2026-09-05.** GT911 identifies itself,
    reports 800×480, and the coordinate mapping was settled by a guided
    four-corner test rather than trusted from the vendor config — see
    "Measured on hardware" in the Touch section. Multi-touch tracking
    renders under the finger with per-track colours.

    **Not verified:** behaviour with more than one finger was exercised
    but not checked against expected track-id semantics, and the INT
    line is only sampled, never used as an interrupt — the driver polls.
    An interrupt-driven path is a Phase-2 concern.
6. **m15** — RTC: read/set time, confirm it survives a power cut.
    **Done, verified on hardware 2026-09-05.** Sets and reads the time,
    ticks correctly, 24-hour mode and BCD confirmed, and the power-cut
    behaviour is measured: **no battery backup is in effect** — see
    "Measured on hardware" in the RTC section.

    **Not verified:** the alarm and countdown-timer registers, and the
    INT line on GPIO6, are untouched. Long-term drift was not measured
    either — the clock was only observed over seconds.
7. **m16** — microSD: mount + read/write with CS held low.
    **Done, verified on hardware 2026-09-05** with a SanDisk SL08G. Runs
    reliably at 20 MHz (908 KB/s write, 601 KB/s read); see "Measured on
    hardware" in the microSD section for the clock sweep, the confirmed
    SD_CS hazard, and the remount-to-recover requirement.

    **Not verified:** anything about long-running or concurrent use —
    the card was only exercised in 128–256 KB bursts from a single task,
    with no display or network traffic competing for the CPU.
8. **m17** — RS485 loopback/echo; check `RO` levels.
    **Driver done; verified only as far as one board can go, 2026-09-05.**
    The direction circuit is confirmed to behave as SPEC describes — see
    "Measured on hardware" in the RS485 section.

    **Blocked, and not answerable in firmware:** the RO level on GPIO43.
    A GPIO read says HIGH at 3.3 V and at 5 V alike and GPIO43 has no
    ADC, so this needs a meter on U7 pin 1. **Blocked, needs hardware:**
    any real bus test — framing, timing, interoperability — needs a peer,
    for which the USB-to-RS485 converter in the board's box suffices.
9. **m18** — CAN (TWAI) loopback then real bus.
    **Driver done and verified on hardware 2026-09-05 up to 250 kbit/s**;
    500 kbit/s and 1 Mbit/s fail on this board with the termination
    switched out — see "Measured on hardware" in the CAN section.

    **Not verified:** interoperability with a real peer. Nothing here
    checks that another node would accept our timing; self-reception
    only proves the loop through our own transceiver.
10. **m19** — isolated DI/DO.
    **Done, verified on hardware 2026-09-05** with both channels bridged
    on the terminal block — see "Measured on hardware" in the isolated IO
    section. This is also the first use of the CH422G direction flip in
    anger.

Dropped from the earlier draft: a battery/power-sense milestone. There
is nothing to sense.

### Explicitly out of scope for Phase 1

Application logic, networking, LVGL, any Phase-2 product behaviour.

---

## UI framework — LVGL 9.5.0

Chosen by the user. v9.5.0 is the current release (checked against the
upstream tag list, not assumed). `include/lv_conf.h` is derived from
`lv_conf_template.h` at that exact tag; everything changed from the
template is listed below.

### Render mode follows from the m13 measurement

**Partial mode.** LVGL renders into two draw buffers and the flush
callback blits only the dirty rectangle into the framebuffer. This is not
a preference: m13 measured the CPU filling PSRAM at 28.4 MB/s, so a whole
768,000-byte framebuffer takes ~25.8 ms against a 25.6 ms frame. FULL and
DIRECT modes both involve full-frame work and run straight into that
wall.

> **Later state (note added 2026-12-28, read from the code).** Partial mode is still
`lvgl_port::Config`'s default and what `m20_lvgl` and `m21_wifi_tls`
run. The product does **not** use it: `m27_ui`, `m28_alarms` and
`m29_soak` set `display::Config::num_fbs = 2` and
`lvgl_port::Config::direct_double = true` — DIRECT mode on two PSRAM
framebuffers. The reasoning that overturned this section is in "The
flicker, and the day it cost" and "Double buffering — the foundation
changed". The header comment of `drivers/lvgl_port.h` still argues for
partial mode and has not been brought up to date.

### LVGL's heap lives in PSRAM

`LV_MEM_SIZE` is 512 kB and comes from PSRAM via `LV_MEM_POOL_ALLOC` →
`heap_caps_malloc(size, MALLOC_CAP_SPIRAM)`.

The template's 48 kB static array in internal RAM was not enough, and the
failure mode is worth knowing: LVGL's benchmark stalled indefinitely on
`lv_draw_buf_create_ex: No memory` while trying to allocate 10–24 kB
draw-layer buffers for its opacity and transform scenes. **It does not
assert on that — it logs a warning and retries forever**, so from outside
it looks exactly like a hung board. Nothing was visible at all until
`LV_USE_LOG` was turned on.

Moving the pool to PSRAM also hands internal RAM back: 175,892 bytes free
after LVGL is up, against 127,228 with the static pool.

### Other changes from the template

| Setting | Value | Why |
|---|---|---|
| `LV_DEF_REFR_PERIOD` | 20 ms | the panel runs at 39 Hz (25.6 ms) |
| `LV_FONT_MONTSERRAT_20/24/26/28` | on | 14 alone is unreadable at 800×480; 24 and 26 are required by the benchmark demo |
| `LV_USE_LOG`, `LV_LOG_PRINTF` | on | see above — without it a stalled LVGL is silent |
| `LV_ASSERT_HANDLER` | `esp_restart()` | the stock handler is `while(1);`, which is indistinguishable from a dead board |
| `LV_USE_SYSMON`, `LV_USE_PERF_MONITOR` | on | the benchmark collects its measurements through these; without them it reports no valid scenes |
| `LV_USE_DEMO_WIDGETS`, `LV_USE_DEMO_BENCHMARK` | on | only linked into the `m20_lvgl_bench` environment |

> **Later state (note added 2026-12-28, read from the code).** Two rows changed after m20.
`LV_FONT_MONTSERRAT_48` is also on (the Focus tab's price).
`LV_USE_PERF_MONITOR` is now 1 only when `M20_BENCHMARK` is defined and
0 otherwise — the overlay flushed 3–4 times a second forever (see "The
flicker", step 1). Also set and not in the table: `LV_LOG_LEVEL` is
`LV_LOG_LEVEL_WARN`.

### Measured on hardware (m20)

Idle demo UI: **1 flush/s**, ~497 `lv_timer_handler()` passes/s. Note the
distinction — handler calls are not frames. An idle UI spins through
hundreds of them having rendered nothing, so the figure reported is flush
callbacks, each a real dirty-area blit.

LVGL's own benchmark, 16 scenes:

```
average FPS        : 15
average CPU load   : 90 %
average render time: 71 ms
average flush time : 17 ms
```

**Render time dominates flush time by four to one.** The bottleneck is
the software rasteriser, not the PSRAM write — which is worth knowing
before optimising the wrong end.

Two caveats. The wiki's 26 fps figure is LVGL 8.4 under ESP-IDF at 21 MHz
PCLK on the 1024×600 panel: a different LVGL, framework, clock and
resolution, so it is related but not comparable. And our render time is
measured with LVGL's heap in PSRAM, so layer-heavy scenes pay for the
slower memory; whether an internal-RAM pool would render faster is
untested, and it did not fit at the size these scenes need anyway.

**Untried tuning lever:** `LV_DRAW_SW_DRAW_UNIT_CNT` is 1, so rendering
is single-threaded on a dual-core part. Raising it is the obvious first
thing to try if the frame rate is not enough. *(Tried after m29: no
gain, reverted — see "The last lever, pulled and put back".)*

**Re-measured with 10-line draw buffers (2026-09-06)**, after m21 forced
the default down from 40: **12 fps, 92 % CPU, 142 ms render, 14 ms
flush**, internal heap 268,116 free after LVGL against 175,892 before.
The 15 fps figure above belongs to the 40-line configuration and no
longer describes the default. See m21's notes for the trade-off.

---

## Phase 2 — the product: a Kraken portfolio and market display

**Scoped with the user 2026-09-06.** The board becomes a desk display
for a Kraken Spot account: what you hold and what it is worth, plus a
watchlist of pairs with charts, and a price alarm that can switch a real
isolated output.

### Decisions

| Decision | Choice | Why |
|---|---|---|
| Account access | **Read-only** | API key gets `Query Funds` + `WebSocket interface` and nothing else. No trading, no withdrawal. |
| Screens | **Portfolio + watchlist, switchable** | 800x480 has the room and LVGL has the widgets. |
| Provisioning | **File on microSD** | m16 works, secrets stay out of the repo, changing a key needs no reflash. |
| Alarm output | **DO0/DO1** | m19 verified both isolated open-drain outputs. |
| Isolated inputs | not used | DI0/DI1 stay free. |

> **Later state (note added 2026-12-28, read from the code).** The product grew past
"Portfolio + watchlist": the tabview now has five tabs — Market,
Portfolio, Chart, Focus, Alarms — plus a boot screen and a hidden status
screen; each has its own dated section below. The isolated inputs are
still unused by the product; only `m28_alarms_selftest` reads them.

> **Superseded 2026-12-31** (storage built in m31, phone setup in m32). The
"Provisioning" row (file on microSD) is replaced by "Setup without the card" (2026-12-31):
phone and touchscreen for setup, the card optional.

### The security posture is the read-only key, and that is deliberate

The API secret has to live in the device's flash to sign requests, and
the USB port that can dump that flash is on the same board. Flash
encryption would fix it, but it burns eFuses irreversibly and makes the
development loop worse.

So the mitigation is chosen at the other end: **a key that cannot move
money is worth little to whoever reads it.** With `Query Funds` and
`WebSocket interface` only, the worst case of a full flash dump is that
someone learns the balances. That is a real cost and the user accepted
it; it is not zero.

> **Later state (note added 2026-12-28, read from the code).** As built (m22 onward), the
secret is **not** stored in flash. It is read from `kraken.conf` on the
microSD card into RAM at boot and stays in RAM for the run. The only
thing this project's own code writes to NVS is the nonce high-water
mark, and `net_wifi` calls `WiFi.persistent(false)` so the core does not
store the WiFi credentials there. The secret therefore sits on the card
(plain text, readable by anyone who pulls it) and in the device's RAM,
not in flash. The conclusion is unchanged: the protection is the
read-only key.

> **Since m31 (2026-12-31)** the secret is in the internal flash (NVS),
unencrypted, as this section first assumed. See
"Setup without the card" (2026-12-31).

Rules that follow, and they are not optional:

- The secret is **never printed**, not at any log level, not truncated,
  not as a length-plus-prefix. Config reporting shows `set` / `missing`.
- The config file is read from the card and **not** copied anywhere it
  can be served, listed or dumped.
- If a future milestone ever wants trading, it does not get bolted on:
  it changes the threat model and has to be re-scoped.

### What the Kraken API forces on the design

Verified against Kraken's own docs on 2026-09-06, not from prose or
examples found elsewhere.

- **Two endpoints, and only one of them needs the secret.**
  `wss://ws.kraken.com/v2` serves public market data with no
  authentication at all; `wss://ws-auth.kraken.com/v2` serves the
  account. The watchlist therefore works even when no key is configured,
  which is also the natural degraded mode.
- **Private WS access is token-based, and the token comes from REST.**
  `GetWebSocketsToken` must be signed like any private REST call, then
  the token goes in `params.token` of the subscribe message. **Tokens
  are valid for 15 minutes**, so the firmware needs a refresh path, not
  a one-shot fetch.
- **The signature, verbatim from the docs:** `HMAC-SHA512 of (URI path +
  SHA256(nonce + POST data))` with the **base64-decoded** secret, result
  base64 into the `API-Sign` header, key into `API-Key`. mbedTLS has all
  the primitives.
- **Rate limits rule out REST polling.** Starter tier is a counter of 15
  decaying at 0.33/s, i.e. one private call per ~3 s sustained. Live
  data must come over WebSocket; REST is then only the 15-minute token
  refresh, which costs nothing.

### The nonce trap, and why it is this board's problem specifically

Kraken requires a strictly increasing 64-bit nonce per key, and the
conventional source is epoch milliseconds. **m15 measured that this
board does not keep time across a power cut** — see the RTC section: no
cell is fitted, and there is no second coin cell to fall back on. After
a cold boot the device therefore has no idea what time it is.

If it then signs with a nonce below the last one used, **every** private
request fails with `EAPI:Invalid nonce`, and the docs note that invalid
nonces additionally trigger rate limiting. The failure is silent in the
sense that nothing on the device is broken — it just never authenticates
again until the clock catches up, which could be years.

**The firmware must not depend on any RTC backup.** The user has neither
a LiPo nor a CR927 fitted and asked explicitly that it work without.
A fitted CR927 backs up the RTC only — it is not a substitute for the
LiPo and does not keep the board running.
So the nonce comes from a **high-water mark in NVS**, not from the clock:

    nonce = max(stored_high_water + 1, epoch_ms_if_time_is_known)

written back before use. SNTP still runs, because the UI wants a correct
wall clock and because it lets the nonce rejoin real time; but
correctness does not rest on it. A fitted cell would make this cheaper,
never necessary.

> **Later state (note added 2026-12-28, read from the code).** A CR927 was fitted on
2026-09-09 ("The coin cell, fitted and proven"). The design above did
not change with it: `nonce::next()` still takes
`max(stored + 1, epoch_ms)` and uses the clock **only** when
`time_sync::source()` is SNTP — an RTC-seeded clock does not advance
the nonce. A block of 1,000 is reserved per NVS write.

### Toolchain findings that shape the milestones

Checked in the installed pioarduino package, not assumed:

- **`esp_crt_bundle` is available** — TLS root certificates are a solved
  problem, no certificate has to be pinned by hand.
- **`esp_websocket_client` is NOT in the prebuilt Arduino libs.** The
  component list has `esp_http_client`, `esp-tls`, `tcp_transport` and
  `mqtt`, but no WebSocket client. So the WS layer is either a userspace
  Arduino library over `WiFiClientSecure`, or built on `tcp_transport`
  ourselves. **Settle this in m25, with a measurement, not a preference.**
- `cJSON` is present, and m25 chose it: per-message nodes are freed on
  return and 70 s of live frames left the heap unmoved.
- **mbedTLS cannot be moved to PSRAM.** pioarduino ships prebuilt IDF
  libraries, so `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC` is not reachable
  without building the core ourselves. Internal RAM is therefore the
  scarce resource, exactly as in the sibling project — the opposite of
  what Phase 1 concluded when only the framebuffer mattered.

> **Later state (note added 2026-12-28, read from the code).** True of the prebuilt core
only. Since 2026-09-06 the product environments build the libraries
with `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`; see "After m29: mbedTLS in
PSRAM, and the chart" for what that returned. `esp_websocket_client` is
still not used — m25 settled on `links2004/WebSockets`.

### Milestone order

The first milestone is a gate, not a feature. m20 left **175,892 bytes**
of internal heap free; the WiFi stack and a TLS handshake both come out
of that same pool and cannot be pushed into PSRAM. If they do not fit
alongside LVGL, the product shape changes — and that must be known
before any UI is built on top of it.

1. **m21 — WiFi + TLS, and the heap budget.**
   **Done, verified on hardware 2026-09-06.** The gate is open, but only
   after the measurement forced a change. See "Measured on hardware
   (m21)" below.
2. **m22 — config from microSD.**
   **Done, verified on hardware 2026-09-06.** See "Measured on hardware
   (m22)" below.
3. **m23 — time and nonce.**
   **Done, verified on hardware 2026-09-06** across a reset and a real
   power cut. See "Measured on hardware (m23)" below.
4. **m24 — the REST signature.**
   **Done, verified on hardware 2026-09-06**, against Kraken's published
   vector and then the live account. See "Measured on hardware (m24)".
5. **m25 — public WebSocket v2.**
   **Done, verified on hardware 2026-09-06**, and the library question
   is settled by measurement. See "Measured on hardware (m25)".
6. **m26 — private WebSocket v2.**
   **Done, verified on hardware 2026-09-06**, with both sockets live and
   a forced reconnect. See "Measured on hardware (m26)".
7. **m27 — the UI.**
   **Done, verified on hardware 2026-09-06**, after a day that ended in a
   toolchain change. See "Measured on hardware (m27)" and the sections
   that follow it.
8. **m28 — alarms on DO0/DO1.**
   **Done, verified on hardware 2026-09-06** with the m19 loopback bridges
   reading the outputs back. See "Measured on hardware (m28)".
9. **m29 — soak.**
   **Provoked faults verified on hardware 2026-09-06**; the long
   unattended run continues. See "Measured on hardware (m29)".
   *(The long run: "The overnight run — 19.5 hours unattended" and "The
   second unattended run — 21.7 hours".)*

### Measured on hardware (m21)

WiFi association, then **three concurrent TLS sessions** held open at
once — `api.kraken.com`, `ws.kraken.com`, `ws-auth.kraken.com` — because
that is the product's worst case: public market data and the private
account socket both live while a REST call refreshes the 15-minute
token. Measuring a single handshake would have flattered the result and
hidden the failure below.

**The first run failed, and that is the milestone's whole value.**
With LVGL configured as m20 left it, the second TLS session could not
allocate:

```
lvgl                internal  137056 free, largest  81908, consumed 129032
wifi associated     internal   87972 free, largest  46068, consumed  49084
tls 1 (api)         internal   45956 free, largest  31732, consumed  42016
tls 2 (ws)          FAILED — mbedTLS -32512, SSL - Memory allocation failed
```

**The cause was LVGL's draw buffers, not TLS.** m20 used 40-line
buffers: 800 x 40 x 2 = 64,000 bytes each, 128,000 for the pair, out of
internal RAM. That is the 129,032 above almost exactly. 40 lines was
never a measured choice — it was the default carried over from m20,
where nothing competed for internal RAM.

**Shrinking them to 10 lines** (16,000 bytes each) opened the gate:

| Stage | Internal free | Largest block | Cost of the step |
|---|---|---|---|
| display + touch | 266,088 | 208,884 | 33,724 |
| LVGL, 2 x 16,000 B buffers | 233,824 | 176,116 | 32,264 |
| WiFi associated | 184,740 | 139,252 | **49,084** |
| TLS 1 — api.kraken.com | 142,760 | 98,292 | **41,980** |
| TLS 2 — ws.kraken.com | 101,528 | 58,356 | **41,232** |
| TLS 3 — ws-auth.kraken.com | 60,264 | 31,732 | **41,264** |
| after a real HTTPS GET | 55,424 | 31,732 | 4,840 |
| all sessions closed | 183,476 | 104,436 | released 128,052 |

Low-water internal RAM for the whole run: **50,036 bytes**. The panel
kept scanning throughout (VSYNC counter advanced at ~40 Hz), so WiFi
traffic does not starve the RGB DMA.

**The numbers to plan with:**

- **WiFi costs ~49 KB** of internal RAM, once.
- **Each TLS session costs ~41.3 KB**, and the figure is strikingly
  consistent across all three (41,980 / 41,232 / 41,264). This follows
  from `CONFIG_MBEDTLS_SSL_MAX_CONTENT_LEN=16384` with no asymmetric
  split: roughly 16 KB in plus 16 KB out plus context, per connection.
- **Draw buffers are the adjustable one.** 10 lines leaves comfortable
  margin. 20 lines would add ~32 KB and drop the post-TLS free figure to
  around 28 KB, which is too close to the edge to want.

**Transport proven, not just negotiated.** `GET /0/public/Time` over
session 1 returned `HTTP/1.1 200 OK` and
`unixtime":1788687819,"rfc1123":"Sun, 06 Sep 26 09:43:39`. So the cert
bundle validates Kraken's chain, and a public endpoint is usable with no
credentials at all.

**Not verified:**

- ~~**What 10-line buffers cost in rendering.**~~ **Measured 2026-09-06**
  by re-running the m20 benchmark with the new default: **12 fps** against
  15, and average render time **142 ms against 71** — smaller partial
  buffers mean more render passes per frame, and the per-pass overhead
  is what doubled. Flush time fell 17 → 14 ms. So the memory was bought
  with about a fifth of the frame rate. For a dashboard that redraws a
  few numbers a second that is unlikely to show; for animation it would.
  There is an unmeasured middle: 16 lines costs ~19 KB more than 10 and
  would leave roughly 41 KB after three handshakes. Also worth knowing
  before tuning: Kraken's WS token matters at *connect* time — a live
  session stays authenticated — so the REST refresh need not overlap
  the private socket, and the realistic peak may be two TLS sessions,
  not three. That would return ~41 KB. Both are options, neither is
  measured; decide in m27 against a real UI.
- **Fragmentation over time.** Closing all three sessions returned
  128,052 of the 128,052 taken, but the largest contiguous block came
  back as 104,436 against 139,252 before — one open/close cycle
  measurably costs contiguity. Whether repeated reconnects keep eroding
  it is an m29 question, and it is the failure mode most likely to kill
  a display that runs for weeks.
- Nothing about throughput, latency, or behaviour on a congested network.

### A test bug worth recording

The first version read the HTTP reply into a 256-byte buffer and
reported "transport unproven" against a perfectly good `HTTP/1.1 200
OK`: the response headers alone are longer than that, so the buffer was
full before the body arrived. It now scans the stream with a rolling
match and holds no window in RAM. **The measurement was right and the
check around it was wrong** — worth remembering when a result looks like
a device failure.

### Measured on hardware (m22)

`/sd/kraken.conf`, `key = value` with `#` comments, read at boot by
`drivers/config_store`. Template committed as `docs/kraken.conf.example`.

**The parser self-test writes files to the card and checks each verdict**,
because the failure paths are the ones that matter and the ones nobody
exercises by hand. **9/9 on the board:**

```
valid minimal          pass  (accepted)
comments and blanks    pass  (accepted)
unknown key            pass  (line 1: unknown key 'api_secrit')
line without '='       pass  (line 1: expected 'key = value')
over-long api_secret   pass  (line 1: value for 'api_secret' is too long)
bad alarm direction    pass  (line 1: alarm direction must be 'above' or
                              'below', got 'sideways')
alarm missing level    pass  (line 1: alarm needs: <pair> <above|below> ...)
valid alarm            pass  (accepted)
full example           pass  (accepted)
```

**Three rules the module exists to enforce**, each chosen against a
specific way this goes wrong:

- **A secret is never printed** — not a prefix, not a length, not a
  truncated form. `report()` shows `set` or `missing`. Verified in the
  full-example output above: `wifi_pass : set`.
- **An over-long value is an error, never a truncation.** A silently
  shortened secret signs requests that Kraken rejects, and that failure
  gets debugged against Kraken for hours.
- **An unknown key is refused, not ignored.** A typo in `api_secret`
  would otherwise leave the device quietly unauthenticated, which looks
  exactly like a Kraken outage.

A malformed file is rejected **as a whole**, never partly applied, and
the secret fields are wiped on the way out.

**Two states are normal, not failures:** no card, and no file on the
card. Both leave the device on Kraken's public feed — watchlist yes,
portfolio no. Verified: with the m16 card in and no `kraken.conf`, the
run reports the state and `[state] ok`.

> **Later state (note added 2026-12-28, read from the code).** That is the behaviour of the
`m22_config` test, and it is **not** what the product builds do. In
`m27_ui`, `m28_alarms` and `m29_soak`, `run()` returns as soon as the
card does not mount or `config_store::load()` fails — a missing file
included — and that happens *before* `display::begin()`
(`src/tests/m28_alarms/main.cpp`, the `if (!loaded)` branch). The panel
stays dark and the reason is on the serial log only. A device with no
card would have no WiFi credentials and so no public feed either; but
"degraded, not dead" is not what the product currently shows. Recorded
here as a gap between the stated intent and the code, not fixed.
(Fixed for `m28_alarms` the same day, by saying so on the glass rather
than by degrading: see "No card, no file, a refused file: said on the
glass".)

**An error message that was right but useless.** The first run rejected
`sideways` with the generic format message instead of naming the bad
word: `%7s` truncated it to `sideway`, and the leftover `s` then broke
the `%f`. Widened to `%15s`. The verdict was always correct; only the
explanation was wrong, which is the kind of thing that costs someone an
evening.

**Not verified:** card removal while running, or a card that fails
mid-read. ~~A real `kraken.conf` with live credentials~~ — loaded on
2026-09-06: WiFi usable, API credentials present, three watch pairs; the
m24 Balance call then used those credentials successfully.

### Measured on hardware (m23)

Two drivers. `time_sync` seeds the system clock from the RTC when the RTC
can be believed, corrects it by SNTP once WiFi is up, and writes the RTC
back. `nonce` issues Kraken's strictly-increasing request nonce from an
NVS high-water mark, never from the clock. **Everything is UTC** below the
UI; local time is m27's problem.

**Three boots, and the third is the one the design exists for.** The
test keeps the last nonce it issued in NVS and, on every boot, asserts
the first new one beats it:

| | Boot 1 — power-on, fresh NVS | Boot 2 — reset | Boot 3 — **power cut** |
|---|---|---|---|
| RTC believed at boot | — (clock unset) | **yes**, 584 ms from SNTP | **no** — clock unset |
| previous boot's last nonce | none | 1788692014189 | 1788692066030 |
| first nonce this boot | — | 1788692015184 | **1788692067025** |
| cross-boot check | — | ok | **ok** |
| after SNTP: nonce − epoch ms | 3 | 3 | 3 |
| RTC OS flag after write | clear | clear | clear |

Boot 3 is the case m15 predicted and this milestone was scoped against:
no backup fitted, so the power cut wiped the RTC, its oscillator stopped,
`time_sync` refused to believe it, and the nonce came purely from flash —
**and still climbed**. With an epoch-millisecond nonce this boot would
have issued something in the year 2000 and locked the key.

**How the numbers fit together**, because they should be checkable:
each boot claims a block of 1,000 above the stored ceiling
(1788692015183 → 1788692016184 → 1788692068025), issues from there
clocklessly, then once SNTP has synced jumps to the clock. The 3 ms
offset from the epoch is the five test nonces plus the print. Flash sees
one write per thousand nonces, and each boot skips ahead by up to a
thousand, which is harmless: Kraken wants increasing, not consecutive.

**Only SNTP may push the nonce forward; the RTC may not.** A battery-
backed RTC set wrong-and-ahead would drag the nonce to, say, 2090 —
still monotonic, still accepted, but the key would then be dead from any
other client using millisecond nonces. SNTP cannot be wrong by decades.
So the RTC seeds the *clock* (boot 2 shows it: 584 ms off after ~50 s,
which is the chip's one-second granularity, not drift) but never the
nonce.

**The RTC's reset default is refused, not just flagged.** Anything before
2020-09-13 (epoch 1600000000) is rejected as implausible, independently
of the OS flag. A clock that says 2000 is more dangerous than one that
admits it does not know.

**Not verified:**

- The serial capture attaches after flashing and missed the first lines
  of every boot — the boot counter, reset reason and the pre-network RTC
  readout. Boot 3's rejection of the RTC is inferred from the
  `clock was unset before sync` line, which prints only on that path;
  the direct `OS flag SET` line was not seen. Solid, but indirect.
- Boot 1's clockless section on a never-written NVS (first nonce should
  be 1, ceiling 1001) was not captured for the same reason.
- Long-term drift between the RTC crystal and the MCU clock — the
  `[alive]` line reports it, but nothing has run for more than a minute.
- SNTP behaviour beyond a single timeout: no retry policy exists yet.
  That is an m29 item. *(Still none, 2026-12-28: in the product build a
  failed WiFi association (20 s), a failed SNTP sync (15 s) or a failed
  `nonce::begin()` during boot ends bring-up — the stage turns red on
  the boot screen, the network task is never started, and nothing
  retries until a reset. Only losses after a successful boot recover by
  themselves.)*
- NVS erase on version change loses nonce history. Announced via
  `lastError()`, not silently; recovery is the next SNTP sync.

### Measured on hardware (m24)

`drivers/kraken_rest`: `sign()` and one `privatePost()`. The signature,
verbatim from the docs and now verbatim in code:

    API-Sign = base64( HMAC-SHA512( base64decode(secret),
                                    path || SHA256(nonce || postdata) ) )

with the SHA256 concatenated as **32 raw bytes, not hex** — the slip every
first implementation makes, and the reason the vector check runs before
anything touches a real key.

**Against Kraken's published example** (secret `kQH5HW/8p1u…`, nonce
`1616492376594`, path `/0/private/AddOrder`, the docs' POST string):

```
computed   4/dpxb3iT4tp/ZCVEwSnEsLxx0bqyhLpdfOpc6fn7OR8+UClSV5n9E6aSS8MPtnRfp32bAb0nmbRn6H8ndwLUQ==
expected   4/dpxb3iT4tp/ZCVEwSnEsLxx0bqyhLpdfOpc6fn7OR8+UClSV5n9E6aSS8MPtnRfp32bAb0nmbRn6H8ndwLUQ==
verdict    MATCH
nonce+1    changes the signature (good)
```

The `nonce+1` line guards against a scheme that ignores the nonce and
still passes the vector by accident.

**Against the live account**, with the read-only key from the card
(m22), SNTP first (m23) so the nonce sits at the clock:

```
POST /0/private/Balance
http       200
kraken     no error — request accepted
assets     2 in the result (values deliberately not shown)
```

Accepted twice, across a reflash — so the NVS nonce demonstrably exceeds
the previous call's at Kraken, on a key that has now been used.

**The reply is not printed.** It is the user's portfolio, and a serial
log ends up in places a portfolio should not — including this session's
transcript. The test reports status, Kraken's `error` array and the asset
count; `-DM24_SHOW_BALANCES` shows the body on the user's own terminal
and nowhere else. The secret is base64-decoded into a 64-byte stack
buffer for the HMAC, wiped through a volatile pointer afterwards, and
`config_store::clearSecrets()` runs the moment the call returns.

**A rule confirmed the hard way, now recorded as method.** Three
milestones in a row (m21, m23, m24) lost the first lines of every boot
because the serial reader attaches after the upload tool exits, and the
firmware's 3-second USB-CDC wait is shorter than that. Attaching first
and resetting through RTS does not work either: **a chip reset
re-enumerates the USB-Serial-JTAG device, and the reader's descriptor
dies with it.** The fix is not cleverer tty handling; it is the rule
Phase 1 already had — **anything worth seeing is reprinted**, so a later
attach sees it. m24 repeats the vector check every 15 s (pure function,
no network, no secret) and never repeats the live call.

**Not verified:** any endpoint other than `Balance`; behaviour on
`EAPI:Rate limit exceeded` (no backoff exists yet — m29; *since then:
backoff on token-fetch failure only, see "Token backoff and night
mode"*); a response
larger than the 2 KB buffer (flagged as truncated, not handled); IPv6.

### Measured on hardware (m25)

`wss://ws.kraken.com/v2`, no credentials. `ticker` for every pair on the
card's watchlist, `ohlc` (1-minute, `snapshot=false`) for the first,
parsed with cJSON, 70 seconds of live market data.

**The library decision, settled the way SPEC asked — by measurement.**
`links2004/WebSockets@2.7.3` was the candidate, and it was checked before
being tried: it has `beginSslWithBundle()`, so the IDF certificate bundle
from m21 works unchanged (an earlier assumption that it would force a
hand-pinned CA was wrong, and was checked rather than acted on), and it
has `const char*` overloads beside its `String` ones. Then the numbers:

| Stage | Internal free | Largest block | Low-water |
|---|---|---|---|
| WiFi up | 255,036 | 212,980 | 250,060 |
| WS connected + subscribed | 208,208 | 159,732 | 199,584 |
| steady, 10 s … 70 s | 210,120 – 210,168 | 163,828 | **199,584 throughout** |

So the socket costs **46,828 bytes** — the ~41 KB TLS session m21
measured plus roughly 5 KB for the library — and over 70 seconds and 105
frames the heap **did not move**: the same low-water at 10 s and at 70 s,
the largest block stable. **The library fits; no in-house client is
justified.** cJSON's per-message nodes are freed on return and leave no
trace at this message rate.

**What arrived**, 70 s: 105 text frames — 33 ticker, 5 ohlc, **62
heartbeats** (Kraken sends one a second while subscribed; that is the
liveness signal m29 will watch), 4 subscribe acks (one per symbol), 1
status (`system online`), **0 parse failures**, largest frame 320 bytes.
Parsed values were sane and moving: BTC/EUR 68,850 → 68,859, ETH/EUR
2,155, ZEC/EUR 1,006 → 1,011 with +16 % on the day, and the current
1-minute candle updating in place.

**For m27, decided here rather than discovered later:** `ohlc` is
subscribed with `snapshot=false`, because the snapshot is up to 720
candles in one frame — far past anything this build buffers. The chart's
history therefore comes either from the public REST `OHLC` endpoint
streamed and parsed incrementally (the m21 GET already proved that
transport), or from a PSRAM-sized frame buffer. m27 picks; both are
options, neither is measured.

**Not verified:** reconnect behaviour — the socket never dropped in 70 s,
so `setReconnectInterval(5000)` has not been exercised; frames larger
than the library's default limit; more than three symbols; what the
library does under a WiFi outage. All m29.

### Measured on hardware (m26)

The product's network shape, all at once: WiFi, credentials from the
card, SNTP, the public ticker socket kept up, and then
`GetWebSocketsToken` (signed REST, m24) → `wss://ws-auth.kraken.com/v2`
→ `balances` with the token in `params.token`. 110 seconds, with a
forced private-socket drop at 70 s.

**It works, end to end:** token of 43 characters, `expires 900`;
`subscribe: ok`; **balances snapshot with 2 assets** — the same count
m24's REST `Balance` returned, which is the cross-check. Heartbeats on
both sockets at one a second, 0 parse failures, 0 unknown channels.
Balance values were never printed; unknown private-channel messages are
reported by channel name only, since they could carry account data.

**Token refresh on reconnect, exercised rather than waited for.** The
token authenticates at *connect* time — a live session stays
authenticated after it expires — so refresh belongs at connect, not on
a timer. The test treats a token as stale after 45 s (product: ~13 min)
and drops the socket at 70 s: the library reconnected within its 5 s
interval, the connect path saw a stale token, **fetched a fresh one, and
landed a second snapshot** — `connects 2, snapshots 2, tokens 2`. The
real 15-minute expiry was **not** waited for; only the mechanism is
proven.

**Memory, and where it goes:**

| Stage | Internal free | Largest block | Low-water |
|---|---|---|---|
| WiFi + SNTP | 253,480 | 208,884 | 248,956 |
| both sockets up | 163,456 | 116,724 | 150,036 |
| after the token REST call | 158,316 | **71,668** | **104,068** |
| steady, 20 – 60 s | 165,396 | 73,716 | 104,068 |
| private socket dropped | 208,652 | 73,716 | 104,068 |
| rebuilt: socket + token + snapshot | 165,120 | 73,716 | 100,680 |
| steady, 80 – 110 s | 165,120 | 73,716 | 100,680 |

Two sockets cost ~90 KB together — ~45 KB each, matching m25. **The
peak is the token call**: a third TLS session for the duration of one
REST round trip, which takes the low-water to ~100 KB.

**The finding m25 could not make: the REST call is what fragments.**
Both sockets up left a largest block of 116,724; one `GetWebSocketsToken`
round trip left it at 71,668, and it never recovered while total free
memory did. The sockets themselves do not fragment — the drop and
rebuild returned 165,120 against 165,396 before, with the largest block
identical at 73,716. So a reconnect cycle is close to free, but **every
reconnect includes a token call**, and whether repeated token calls
keep chipping at the largest block is exactly the m29 question, now
with a specific suspect.

**For m27, a warning with numbers.** This run had no display and no
LVGL. m21 measured display + LVGL (10-line buffers) at ~66 KB of
internal RAM. Subtracted from this run's 100 KB low-water, the product's
worst case — both sockets, a token call in flight, the UI drawing — is
in the region of **35 KB**. That is not a comfortable number, and it is
an estimate, not a measurement. m27 measures it before anything else.

**Not verified:** the real 15-minute token expiry; the `balances`
`update` path (no ledger activity occurred during the run); reconnect of
the *public* socket; behaviour when the token call itself fails mid-
reconnect; any WiFi outage. The API key and secret stay resident in RAM
for the life of the run, because the token refresh needs them — that is
the product's reality, and it is why the read-only key matters.

### Measured on hardware (m27)

Everything at once for the first time: display + touch + LVGL with the
10-line buffers, WiFi, card config, SNTP + nonce, the signed token call,
both sockets, and two screens (Market, Portfolio) in an LVGL tabview.
Product logic now lives in **`src/app/`** — `market`, `account`, `ui` —
kept out of `drivers/` because it knows about Kraken and screens; the
m27 test is glue plus heap reporting.

**The number m26 asked for.** m26 estimated the worst case near 35 KB.
Measured, 90 s with everything live:

| Stage | Internal free | Largest block | Low-water |
|---|---|---|---|
| display + LVGL + UI built | 235,248 | 180,212 | 233,256 |
| WiFi + SNTP | 185,512 | 143,348 | 180,264 |
| token fetched (no socket yet) | 184,488 | 100,340 | 132,704 |
| both sockets up | 95,476 | 53,236 | 84,472 |
| steady, 20 – 90 s | 97,420 | 54,260 | **84,472, unmoved** |

**84 KB, not 35.** Two things account for the difference. The token is
now fetched *before* the private socket exists and again in its
DISCONNECTED handler (`app/account.h`), so the REST session never
overlaps both sockets — the lever the sanity check named, and it cost
nothing. And the run's actual low point was the two TLS **handshakes**
running concurrently, which is transient; m26's arithmetic had added
steady-state figures that never coincide. The lesson is the same one
Phase 1 taught: an estimate built from separately measured parts is a
bound, not a prediction. Measure the combination.

**Fragmentation, again the token call.** Largest block 143,348 after
WiFi, 100,340 after the token round trip, 54,260 steady with both
sockets. Same signature as m26, now with the UI's allocations on top.
m29's soak watches this figure, not free memory.

**The feed, end to end on the glass:** market socket live with
heartbeats ~400 ms old, account socket live at ~650 ms, balances
snapshot with 2 assets, and the valuation pair for the non-fiat asset
resolved to a symbol already on the watchlist (idempotent add: `symbols
3` before and after). The Portfolio screen values each asset from its
`<ASSET>/<fiat>` ticker, counts the fiat 1:1, shows `—` and excludes
from the total anything without such a pair. Kraken cross-rates and
third-currency conversion are recorded as a later stage; the watchlist
is card-only, not editable on the glass — also a later stage.

**A known inefficiency, measured and then fixed the same day:** ~24
flushes/s at a 1 Hz refresh, because `lv_table_set_cell_value`
invalidates whether or not the text changed. See the user's first look
below.

**The user's first look, and what it found.** Tabs switched on tap;
tables and values were correct; the status line was right. Three
things were wrong, and the third was the important one:

- **Swiping between tabs was unreliable** and the Market table scrolled
  with only three rows. The theme gives a table's MAIN part a border,
  a radius and padding — the "white box" the user saw — and that
  padding made the content overflow. Fixed: MAIN border/radius/padding
  zero, tab pages unpadded, tables scroll **vertically only** so a
  horizontal swipe belongs to the tabview, and no elastic/momentum.
- **~24 flushes/s idle**, because every refresh rewrote every cell.
  Fixed: a cell is written only when its text changed. Idle is now
  ~10/s, most of it the clock in the status line.
- **"Sluggish — as if touch were sampled every 3 seconds."** It was, near
  enough, and the user's guess ("do we use the same CPU for
  everything?") was the cause. Checked at the source:
  `WiFiClientSecure::available()` calls `mbedtls_ssl_read(ctx, NULL, 0)`,
  which fetches the next TLS record through a **blocking `recv()`**
  bounded by the socket's receive timeout. With two sockets polled from
  the Arduino loop, each pass could wait up to a heartbeat interval on
  each — and LVGL, including touch sampling, ran only in between. m25
  and m26 never noticed because they had no UI.

**Fixed by architecture, not by tuning: the network runs on core 0.**
`app/net_task` owns both sockets and the token call in a FreeRTOS task
pinned next to the WiFi stack; the Arduino loop on core 1 keeps LVGL,
touch and the 1 Hz refresh. The market and account tables are shared
under one recursive mutex — writers hold it for a few dozen bytes,
`ui::refresh()` copies under it and formats outside it. The UI never
touches a socket: `market::addSymbol()` queues, the net task sends.

What it cost, measured (60 s, everything live):

| | single core (before) | two cores (after) |
|---|---|---|
| steady internal free | 97,420 | 86,208 |
| largest block | 54,260 | **39,924** |
| low-water | 84,472 | 73,520 |
| both sockets up after | ~5 s | ~15 s |

The task's 10 KB stack is the 11 KB, and it landed mid-heap, which is
why the largest block fell by more than that — worth knowing for m29,
and a lever exists (a static task stack placed deliberately, or in
PSRAM if the core allows it). The slower bring-up is the two TLS
handshakes sharing core 0 with the WiFi task; steady-state heartbeats
are unaffected.

### The flicker, and the day it cost — recorded so it is not repeated

After the two-core change the user reported three more things: swipe
between tabs unreliable, transitions dropping to ~2 fps, and **a flicker
in the first table column right after boot that a swipe cured and a tap
did not.** What follows is what was tried, in order, because the order
is the lesson.

1. **Instrumented the flush.** The last flush rectangles were logged. In
   idle LVGL flushed exactly three things — the perf-monitor overlay
   bottom-right 3–4×/s, the status clock bottom-left 1×/s, and the odd
   ticker cell from x=200 — and **never column 0.** So the flicker was
   not an LVGL redraw. Good instrumentation; it ruled out the obvious.
2. **Logged the tabview scroll offset** before and after the user's
   swipe: 0 → 800 → exactly 0. The "table sits one pixel off after a
   swipe" theory died on the data.
3. **Cache theory:** the framebuffer is in PSRAM behind a write-back
   cache, `bb_invalidate_cache = 1` discards lines the bounce copy has
   read, and the flush was a raw memcpy with no writeback — dirty lines
   could be lost. Routed the flush through `esp_lcd_panel_draw_bitmap`:
   **flicker gone — and the UI died** (0 fps, touch dead, WiFi
   association stretched to 20 s). The RGB driver's `draw_bitmap` does
   more than copy and write back; its source is not in the prebuilt
   core, so what exactly is unknown. Very likely a whole-framebuffer
   cache writeback per call.
4. **Same writeback via `esp_cache_msync`** on the touched rows, counted:
   **0 failures, and the flicker was back.** So the writeback was never
   the cure — theory 3 died too. The `draw_bitmap` build had "fixed" it
   by starving LVGL. Left in place anyway: a CPU writer of a PSRAM
   framebuffer should write back, and it is measured harmless.
5. **`bb_invalidate_cache = 0`:** the UI died again. The framebuffer
   streams through a 64 KB cache at ~30 MB/s; without the per-strip
   invalidation it evicts everything else — LVGL's heap is in PSRAM —
   and the system crawls. That is precisely what the flag is for. The
   flag stays on.
6. Also along the way: tab animation at 0 ms broke swiping (LVGL's
   scroll-snap never completes); 150 ms works and a 2-fps slide of
   150 ms is one frame. Column widths summed to 790, not 800, which is
   why cell borders stopped short of the edge.

**What this says, taken together:** every symptom since m20 — tearing
on swipes, the 2-fps slide, and a flicker that appears only while LVGL
is active — comes from **one decision, not from tables**: partial mode
into a single framebuffer *that the panel is scanning live*. LVGL writes
the same PSRAM buffer the bounce ISR reads ~1,900 times a second. The
contention is the mechanism; which exact artefact it produces is
timing.

**The mistake in method:** four one-variable experiments flashed onto
the user's device in a row, each with its own failure, when the second
result already said the theory was wrong. The right move at that point
was to stop and change the foundation.

### Double buffering — the foundation changed

`display::Config::num_fbs = 2` (two 768 KB framebuffers in PSRAM, which
has 7 MB free) and `lvgl_port::Config::direct_double`: LVGL renders
straight into the **back** buffer in `LV_DISPLAY_RENDER_MODE_DIRECT`,
and on the last dirty area of a frame `display::presentBuffer()` waits
for VSYNC (a binary semaphore given in the VSYNC ISR) and switches the
scanned buffer through `esp_lcd_panel_draw_bitmap` with the framebuffer
pointer — esp_lcd's documented switch, no pixels copied. LVGL keeps the
two buffers in sync itself. This is Espressif's and the vendor's own
anti-tearing setup for RGB panels; m20 rejected it on m13's bandwidth
figure, but that figure was for FULL mode, and DIRECT only renders what
changed.

Measured, 60 s with everything live:

| | partial, single FB | **direct, double FB** |
|---|---|---|
| internal free after LVGL | 235,216 | **267,228** (no internal draw buffers) |
| steady internal free | 86,208 | **~118,000** |
| low-water | 73,520 | **106,196** |
| VSYNC timeouts | — | **0** in 2,321 frames |
| frames presented | — | ~1/s idle (the clock) |
| LVGL handler, max single pass | not measured | **33–59 ms** idle, 168 ms once while building the tables |

The handler figure is the touch-latency figure — LVGL samples the
touch controller inside the handler — so it is now measured rather than
described.

### Three more findings on the double buffer, each with its own evidence

**1. Write the back buffer back before presenting it.** A new flicker
appeared below the text in column 1 down to the clock — the clock being
the *last* thing drawn per frame. In DIRECT mode LVGL renders into the
PSRAM back buffer through the CPU cache; at the switch the last-written
lines are still dirty in cache, the bounce copy's invalidation discards
them, that buffer stays stale there, and the two buffers alternate on
every present. Fix: before `presentBuffer()`, `esp_cache_msync` the rows
of this frame's flush areas *and* the previous frame's (LVGL copies
those from the front buffer into the back buffer before rendering).
Counted at 0 failures; no measurable cost.

**2. Switch before VSYNC, not after.** With the switch made right after
a VSYNC wake, the user saw a background-coloured band at the bottom of
the panel whose height tracked the bounce size (~4 px at 10 lines, ~8 at
20). The prebuilt core has `CONFIG_LCD_RGB_RESTART_IN_VSYNC=y`: the
driver re-primes its bounce buffers from the current framebuffer at
every frame start. Switching just after that moment landed on a frame
whose first strips were already pre-filled from the old buffer. Now the
switch is made immediately and the driver takes it at the boundary. The
regular band went away; 20-line bounce buffers were tried and reverted
(the band merely doubled).

**3. What remained, and what it was.** One event in three minutes, from
idle, not from touch. Two detectors were added: the largest gap between
VSYNC interrupts per 10 s window, and a count of NVS writes. At the
user's timestamp the VSYNC gap was **25.6–25.8 ms in every window** and
NVS writes stayed at 2 for the run. So the ISR was never blocked; the
bounce refill lost the PSRAM bandwidth race while the clock kept
ticking — m13's "a starved panel is invisible to software", now with a
timestamp. The same window showed an LVGL pass of **234 ms at idle**:
`lv_table` invalidates the whole object for any one cell change, so a
single ticker tick re-rendered 800x388 px of text into PSRAM on the
same core the refill ISR runs on.

Fix at the source: **tables are now grids of labels.** A label
invalidates only itself, so a tick redraws one ~190x42 px cell — about
30x less PSRAM traffic — and there is no table scrolling and no border
that stops short. Measured: idle handler max **31–33 ms** with live data
against 234 ms before. The cache writeback is also chunked at 32 KB so
it never holds interrupts off for long. *(4 KB since the evening of
2026-09-06 — `CHUNK` in `lvgl_port.cpp`; see "The stale-display
stall".)*

**4. It was never the display path. Isolated 2026-09-06.** With the
label grids the idle flicker still returned within minutes. Two more
levers were tried and reverted — a 24-line vertical front porch (no
change) — and then, as promised, no more fixes: an **isolation build**,
`m27_ui_nonet`, identical in every respect but with the network left
off. **Clean for five minutes**, including tab switches and swipes,
where every networked build had flickered within one or two. The
trigger is network activity on core 0. The display path — double
buffer, writeback, switch timing, label grids — is sound, and each of
those changes fixed the thing it was meant to fix.

**Why network activity starves the panel, and why the vendor's build
does not.** The bounce refill ISR reads the framebuffer from PSRAM
~1,900 times a second. On the ESP32-S3, flash and PSRAM share one
cache path; a flash cache miss stalls PSRAM access for its duration.
Network code — WiFi, lwIP, mbedTLS, the WebSocket library — executes
from flash on core 0, and every instruction-cache miss it takes is a
flash read the refill has to wait behind. Espressif's fix for exactly
this symptom is **XIP from PSRAM**: `CONFIG_SPIRAM_FETCH_INSTRUCTIONS`
and `CONFIG_SPIRAM_RODATA`, which move code and constants into PSRAM
so the hot path never touches flash. Checked against both configs:

| | prebuilt Arduino core | vendor's IDF build for this board |
|---|---|---|
| `SPIRAM_FETCH_INSTRUCTIONS` | **not set** | **y** |
| `SPIRAM_RODATA` | **not set** | **y** |
| `LCD_RGB_RESTART_IN_VSYNC` | **y** | not set (IDF default) |
| `LCD_RGB_ISR_IRAM_SAFE` | not set | not set |
| PSRAM clock | 80 MHz | 80 MHz |

Same PSRAM speed. The vendor is not faster; the vendor keeps flash out
of the refill's way. **None of these are settable against the prebuilt
libraries** — they are the compiled core.

**The decision this puts to the user.** CLAUDE.md settled the toolchain
on the pioarduino Arduino core, and it has carried ten Phase-1 and seven
Phase-2 milestones. But the remaining defect lives in the one place that
core cannot be changed. The options:

1. **`framework = arduino, espidf`** — pioarduino's hybrid: ESP-IDF
   built from source with our own `sdkconfig.defaults`, Arduino kept as
   a component. Every driver, `app/` module and library stays as is
   (`Serial`, `WiFi`, `WiFiClientSecure`, `WebSockets`). Unlocks XIP
   from PSRAM, `RESTART_IN_VSYNC` off, `ISR_IRAM_SAFE` on, and — the m21
   wish — mbedTLS allocating from PSRAM. Cost: IDF builds from source
   (minutes, not seconds), and a day to get the sdkconfig right.
   **Recommended.**
2. Pure ESP-IDF: also replaces the Arduino-level glue. More work, no
   extra benefit over 1 for this problem.
3. Stay: accept an intermittent flicker whenever the network is busy.

**Touch, verified both ways.** A report of touch being "sluggish to
dead" on the isolation build led to two checks. m14's corner test —
the reference that passed in the morning — hit all four corners again
with the identical mapping, so the GT911 is healthy. Then the isolation
build with counters in LVGL's read callback, with the user at the
glass: `pressed` 4 → 85 → 17 per 10 s window at sane coordinates, LVGL
handler max 13 ms, and the user's own verdict: *very* responsive. (An
earlier 0-pressed reading was taken while nobody was at the panel and
is void — as was the first m14 run; a touch test without a person is
not a test.) So: **without the network the device is flicker-free and
fast.** Everything that still degrades it — the flicker *and* the
sluggishness the user felt on networked builds — arrives with the
network, through the same mechanism: LVGL renders into the PSRAM the
refill ISR reads, and core 0's flash traffic stalls both.

### The toolchain change, done: HybridCompile (2026-09-06)

The user chose option 1. It turned out smaller than described: not
`framework = arduino, espidf` — that is pioarduino's full
Arduino-as-component route, which wants a hand-written sdkconfig and
failed at `CONFIG_FREERTOS_HZ=1000` — but **`custom_sdkconfig`** under
the env with the framework left at `arduino`. The builder says it in its
own source: *"HybridCompile is always framework = arduino"*. With that
option set, pioarduino rebuilds the Arduino core's IDF libraries from
source (IDF 5.5.5, the same version as the prebuilt core) using the
prebuilt sdkconfig plus our keys, and swaps them into the shared
framework package. Eight minutes the first time; ~90 s after.

```
custom_sdkconfig =
    CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y
    CONFIG_SPIRAM_RODATA=y
    CONFIG_LCD_RGB_RESTART_IN_VSYNC=n
    CONFIG_LCD_RGB_ISR_IRAM_SAFE=y
```

Verified in the rebuilt libraries' sdkconfig: all four as intended,
octal PSRAM and QIO flash applied from `memory_type`. One prerequisite
surfaced: the IDF pass resolves `board_build.partitions` against the
project directory, so `default_16MB.csv` now lives as a byte-identical
copy under `partitions/`.

**One silent failure caught by its own diagnostic.** With
`ISR_IRAM_SAFE=y` the driver refuses a VSYNC callback that lives in
flash. The first hybrid run reported `panel vsync 0` and a 0.0 ms gap —
the registration had failed and nothing checked its return. `onVsync`
is now `IRAM_ATTR`, the registration is checked and reported, and the
second run shows the panel at 39 Hz with a 25.6 ms gap again.

**Measured, hybrid build, full network, 60 s:** low-water **102,024**
internal (XIP costs no internal RAM), handler max 21–38 ms, 0 slow
passes, 0 writeback failures, both sockets live.

**Still needed on core 4.0.0 (2026-12-29).** Its prebuilt libraries have
the same defaults for these keys. The same firmware built without
`custom_sdkconfig` flickers (the user, at the glass); with it, it does not.
From the log, with / without: internal heap free 200 KB / 135 KB, low-water
183 KB / 84 KB, frames the panel did not count as complete 0 / 5 in two
minutes. The mbedTLS key had to change from `EXTERNAL_MEM_ALLOC` to
`DEFAULT_MEM_ALLOC`; `platformio.ini` says why. The keys were tested
together, not one by one.

**Phase-1 environments, and a cost to know about.** `m10_skeleton`
built fine after the hybrid — but the build took 128 s and **restored
the original libraries** into the shared package: an env without
`custom_sdkconfig` gets the stock core back, an env with it gets the
rebuilt one, and pioarduino swaps between them on every change of env.
So alternating between a Phase-1 env and `m27_ui` costs a library
restore/rebuild each time (minutes, up to the full eight for the hybrid
direction). Not a correctness problem — each env always gets the
libraries its config says — but a reason to batch work by env, and the
reason the earlier sentence here claiming "no restore" was wrong.

**The verdict, and a soak for free.** The user, next morning: *no bar,
no flicker.* The board had by then run **91 minutes** unattended with
the full network up: both sockets live, heartbeats under 200 ms old,
**0 reconnects**, internal heap 115,100 free with low-water 95,024 and
the largest block 71,668, **213,411 panel frames at a steady 25.6 ms
gap, 0 VSYNC timeouts, 0 writeback failures**, LVGL handler max 21 ms.
So the diagnosis held: the flicker was core 0's flash traffic stalling
the panel's PSRAM refill, and XIP from PSRAM — the vendor's own
setting — removes it. Every symptom since m20 is now accounted for.

**Correction, the same evening.** The 91-minute figure proved the
*network* side — sockets, heap, panel timing — and not the display. The
first m28 product build on the same libraries showed a frozen clock and
"dead" touch while its log reported a present per second and touch
polls with a registered press: the firmware was drawing into a buffer
the panel never switched to. Without `RESTART_IN_VSYNC` the driver no
longer took our framebuffer switch at the frame boundary — the stock
core's per-VSYNC restart had been carrying it. Fix:
`esp_lcd_rgb_panel_restart()` right after the switch in
`display::presentBuffer()`, one restart per presented frame instead of
one per VSYNC. After a reset the user saw the clock tick each second
and touch respond, and confirmed it again after ten minutes with the
network up: clock ticking, touch fluid, no bar, no flicker — this time
with the clock watched. Whether the 91-minute run's display was frozen
from the start or degraded later is unknown; nobody looked at the clock.
The lesson is recorded above the numbers: a display's health is not in
its own log. Ask about the clock.

**m27 is done.** Screens: Market and Portfolio in a tabview, label
grids, status line with UTC clock and link state. Touch immediate,
swipe clean, no tearing, no flicker. Everything above it is the record
of how it got there.

> **Later state (note added 2026-12-28, read from the code).** `app/ui` is shared by every
environment from `m27_ui` on, so the `m27_ui` build today also shows the
later tabs (Chart, Focus, Alarms). Its `main.cpp` was not extended with
them: it does not call `alarms::begin()` or `alarms::evaluate()`, does
not seed a chart pair, does not apply the card's time zone and has no
boot screen. The product build is `m28_alarms`.

**Not verified:** mbedTLS in PSRAM (`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC`),
deliberately left for a separate change so the toolchain change
measured alone; runs longer than 91 minutes, WiFi outages, token expiry
for real — all m29.

### Measured on hardware (m28)

`app/alarms`: thresholds from the card (`alarm = <pair> above|below
<level> [do0|do1]`, parsed since m22), evaluated once a second against
the market table, driving the CH422G open-drain outputs from the UI
task only. On the glass: a red banner across the bottom while any alarm
is fired — *tap to acknowledge* — and an "alarms N armed" note in the
status line otherwise.

**The state machine, and why it has three states, not two:**

    ARMED  --condition true-->  FIRED   output asserted, LATCHED
    FIRED  --acknowledge-->     ACKED   output released
    ACKED  --condition false--> ARMED

The latch: an output that followed the price tick by tick would chatter
a relay at the threshold and be off again before anyone looked. The
third state: an acknowledged alarm must not fire again on the next tick
merely because the price is still where it was — it re-arms only once
the price has crossed back.

**Self-test, with the m19 bridges DOUT0→DIN0 and DOUT1→DIN1 still
fitted.** Two alarms derived from the first live price so both fire at
once, one per output:

```
BTC/EUR last 68621.80: alarms set above 68553.18 (DO0) and below 68690.42 (DO1)
both alarms FIRED — outputs asserted, latched
after fire            DO0=1 DO1=1 -> DI0=1 DI1=1
acknowledged — outputs released
after acknowledge     DO0=0 DO1=0 -> DI0=0 DI1=0
10 s after ack: 2 of 2 still ACKED — no re-fire while the price stays past the level
RESULT: ok
```

Fire, latch, drive, read back through the bridges, acknowledge, release,
no re-fire — the whole loop on hardware, with the rest of the stack
unmoved (low-water 102,156, VSYNC gap 25.6 ms). The readbacks are the
test's deliberate exception to the m12 rule: three single input reads,
never a poll.

**Scope, stated plainly because the user asked:** these alarms are
*local*. They compare the public ticker with a threshold and signal —
outputs and banner. They never touch the account and cannot: the key
is read-only by the Phase-2 decision. An emergency sell belongs in a
Kraken stop-loss order, executed server-side whether or not this device
is alive. The device's alarms are for noticing, a complement to Kraken's
orders and not a substitute. Editing thresholds on the glass is a later
stage, like the watchlist. *(Done 2026-09-07 — "Alarms set on the
glass". The watchlist is still card-only.)*

**The banner tap, by a finger (2026-09-06, evening):** the self-test
run again with the user at the glass — `acknowledged by touch on the
banner`, `DO0=0 DO1=0 -> DI0=0 DI1=0`, both still ACKED ten seconds
later, `RESULT: ok`. **Not verified:** a real card alarm crossing a real
market level; more than two alarms on one output; the pair-not-priced
case beyond "nothing to decide".

### Measured on hardware (m29)

`m29_soak`: the m28 product loop plus a schedule of provoked faults,
each triggered from the firmware itself so that the paths that had never
run could be made to. Socket drops are requested by the UI task and
executed on the net task — a socket is dropped by its owner.

| t | Fault | What happened |
|---|---|---|
| 120 s | `WiFi.disconnect()` | both sockets DOWN within 10 s; the account's DISCONNECTED handler tried a token fetch with no network — `TLS connect to api.kraken.com failed`, logged, no crash |
| 150 s | `WiFi.reconnect()` | both sockets up by 160 s, fresh token, resubscribed — `tokens 2, reconnects 1/1` |
| 240–480 s | private socket dropped ×5, a minute apart | each back within 10 s; `tokens 3 → 7`, `reconnects 1/6` |
| 570 s | public socket dropped | back within 10 s, `reconnects 2/6` — its reconnect path had never run before |

> **Later state (note added 2026-12-28, read from the code).** The table is the schedule
of this first run. `m29_soak` now carries the eight-phase schedule of
"The observed run" below — phases start at 0, 60, 100, 160, 220, 280,
340 and 520 s (WiFi off at 60 s, on at 100 s, private socket dropped at
160 and 220 s, public socket at 280 s). The comment block at the top of
`src/tests/m29_soak/main.cpp` still lists the old times. `m29_soak` was
also not carried along with the later product work: it has the night
mode and `alarms.conf` loading, but no boot screen, it seeds the clock
from the RTC after WiFi rather than before, and its 10 s report lacks
the clock and refresh probes.

**The heap question m26 raised, answered.** Largest free internal block
after each of the five token calls: **65,524, 65,524, 65,524, 65,524,
65,524.** The first token call of a run fragments the heap once
(71,668 → 65,524 here); repeated ones do not chip further. After the
public-socket rebuild it was 67,572. m26's suspect is cleared.

**The real worst case is the WiFi rebuild, not the token call.**
Rebuilding both sockets at once, with the token fetch and WiFi
re-association on top, took the low-water from 99,704 to **55,292** and
the largest block momentarily to 36,852. That is the product's floor —
and it held, with both sockets back inside ten seconds.

**The UI through all of it:** 0 slow LVGL passes in eleven minutes,
handler max 51 ms, VSYNC gap never above 25.6 ms, 0 VSYNC timeouts,
0 writeback failures. The display did not notice the network die and
come back.

### The observed run — the protocol on the glass

The user's idea, after a day in which "nobody looked at the clock" cost
hours: the soak tells the observer **on the display** what to watch for
in each phase, and two buttons — **Yes / No** — log the verdict with a
timestamp. The observation is part of the test record, not a question
asked afterwards. Eight phases, one fault each, the seventh done by the
user: a **deauth from the access point** — the unexpected disassociation
no firmware-triggered fault can produce.

| Phase | Fault | Observed (Yes/No, at) | The log's side |
|---|---|---|---|
| 1 Baseline | — | **YES** 34 s | — |
| 2 WiFi off | `WiFi.disconnect()` | **YES** 81 s | both sockets down; token fetch without network failed cleanly |
| 3 WiFi back | `WiFi.reconnect()` | **YES** 133 s | both up by 133 s, token 2 |
| 4 private socket | drop on the net task | **YES** 173 s | back <10 s, token 3 |
| 5 private socket | drop | **YES** 231 s | back <10 s, token 4 |
| 6 public socket | drop | **YES** 321 s | back <10 s, reconnects 2/3 |
| **7 Deauth at the AP** | **the user** | **YES** 440 s | market DOWN at ~433 s, **both back by 443 s on the core's own auto-reconnect**, token 5, reconnects 3/4 |
| 8 End | — | **YES** 533 s | — |

Clock ticking, touch fluid, no bar, no flicker — in every phase, by the
person watching, with the network dying and rebuilding underneath.

**Numbers across the run:** largest free block 65,524–73,716 throughout,
no downward trend across five token calls and two WiFi rebuilds. The
AP-side deauth produced the same floor as the scripted outage — low-water
**52,428** — which is now the product's measured worst case, seen twice.
VSYNC gap never above 25.7 ms. The 80 slow LVGL passes (max 111 ms) are
the user's interaction — tab switches and the panel's own redraws on
each phase and answer — not idle work; the observer saw nothing of them.

**Not verified:** the real 15-minute token expiry on a session that
never drops (the token is refetched on every reconnect, so it matters
only then; the 91-minute run's session stayed subscribed past 15 min);
card removal while running; rate-limit backoff (none exists; nothing
here exceeded a call a minute); a run of days. *(Token-fetch backoff
came the same evening — "Token backoff and night mode"; the unattended
runs are further down.)*

### After m29: mbedTLS in PSRAM, and the chart (2026-09-06, evening)

**mbedTLS in PSRAM.** Two more keys in `custom_sdkconfig` —
`CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC=n`, `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`
— one library rebuild (538 s), verified in the rebuilt sdkconfig, and
measured alone before anything else changed on top:

| | before | **after** |
|---|---|---|
| internal free, both sockets up | ~115,000 | **193,024** |
| largest block | 71,668 | **143,348** |
| low-water | 95,024–102,156 | **176,024** |

That is the two TLS sessions, ~41 KB each, out of internal RAM — the
m21 wish, delivered by the toolchain change. Sockets came up in the
usual time; VSYNC gap 25.6 ms throughout. Not yet re-run under the m29
fault schedule with the new libraries; that is the next thing to do
with the observer at the glass.

**The chart.** The m25/m27 question — where the history comes from —
decided and built: `app/history` fetches `/0/public/OHLC` over one
HTTPS session **on the net task before either socket exists** (the same
no-overlap rule as the token call) and **parses the reply as it
streams**: a small state machine over the bytes keeps the close and the
start time of each candle; 720 candles are 5.8 KB in PSRAM and the
~70 KB JSON never exists in memory. `market` subscribes the WS `ohlc`
channel for the chart symbol (`snapshot=false`) and forwards each live
candle; `history::onCandle()` updates the last candle in place or
appends a new one. The Chart tab draws an `lv_chart` line of all
candles, redrawn only when the data changed and at most every 10 s —
a full chart is the largest area LVGL draws (~105 ms), and the live
candle moves with every trade. Kraken's names differ between APIs:
WebSocket v2 says `BTC/EUR`, v0 REST wants `XBTEUR`; `restPair()` maps.

Measured: `history: 720 candles of BTC/EUR at 60 min` — 30 days hourly —
on the first attempt, before the sockets, with no visible effect on
their bring-up.

**The chart's first look, and the second frozen display.** The user
saw the chart render — and a title reading `BTC/EUR f f% over 0h
(322122547 x 1089520972 min)`: `lv_label_set_text_fmt` uses LVGL's own
formatter, which has no `%f` unless `LV_SPRINTF_USE_FLOAT` is on, so
the floats printed as `f` and every argument after them was garbage.
Fixed with `snprintf` into a buffer. Then, on trying to swipe off the
chart tab: **clock frozen, touch dead — and the log alive**, 4,794
handler passes per window, a present a second, a tab switch registered
at 317 s. The same class as the 18:20 episode: the firmware presenting
into a buffer the panel does not switch to.

**This time the driver source was there to read** — the HybridCompile
build compiles IDF 5.5.5 from `framework-espidf/components/esp_lcd/rgb/
esp_lcd_panel_rgb.c` — and it corrects two of my earlier claims:

- **The framebuffer switch is taken by the bounce refill**, not by any
  restart: `bb_fb_index = cur_fb_index` when `bounce_pos_px` wraps to 0
  at a frame's end. `draw_bitmap(fb)` only sets `cur_fb_index`.
- **`esp_lcd_rgb_panel_restart()` sets a flag** that the VSYNC-end
  handler reads. With `RESTART_IN_VSYNC=y` the handler restarts every
  frame regardless. With it **off**, an `#else` path restarts on the flag
  *or on its own desync detector* (`bb_eof_count < expect_eof_count` —
  fewer bounce EOFs than expected, i.e. a starved refill), and that
  restart resets `bounce_pos_px` only if it is more than two strips off.
  A restart out of a half-desynchronised state is exactly the kind of
  path in which a frame never "ends" regularly — and then the switch is
  never taken. Chart renders (~105 ms of PSRAM traffic) are exactly what
  starves the refill.

So the "restart after switch" fix of 18:23 was not the mechanism it
was described as; it worked by reaching the same handler path. **The
setting goes back to `CONFIG_LCD_RGB_RESTART_IN_VSYNC=y`**: every frame
re-armed at VSYNC, the switch deterministic. The band it once produced
was our switch-after-VSYNC timing, fixed on its own; the flicker
attributed to it was XIP, fixed on its own. The vendor runs without it
because the vendor does not double-buffer this way.

One bug of mine on the same path: which framebuffer LVGL rendered into
was decided by comparing `px_map` with the buffer's *first byte*; in
DIRECT mode `px_map` may point inside the buffer. Now by address range.

Also: the chart is drawn from every third candle — 240 segments across
780 px lose nothing visible and cost a third of the render.

**With `RESTART_IN_VSYNC=y` flashed:** the user swiped through all three
tabs — fluid, clock ticking — and then hit "stuck" again on the chart
tab. The log said something different from 19:50: **the loop was busy,
not the display stale** — four full-content renders a second
(`[0,56-799,443]`, 85–106 ms each), touch pressed samples registered,
and it cleared by itself. That is LVGL's **scroll momentum**: a swipe
keeps the tab content moving, and re-rendered every frame, for up to a
second; in direct mode a full content render costs ~90 ms, so fifty
such frames are four or five seconds in which no touch is sampled. On
the chart tab each frame is dearer, so it showed there first. Fixed:
momentum and elastic overscroll off on the tab content (a swipe snaps
at once — the 150 ms animation is two frames), the chart hidden while
the content scrolls, and the chart at 120 points. A three-minute
reproduction with the user swiping chart→portfolio repeatedly: no
stall, reports every 10 s without a gap, slow passes only in bursts of
three or four per swipe.

**Seen once, not reproduced:** a ~30 s freeze *in* a transition from
the chart tab to the portfolio tab, after which everything ran. Thirty
seconds is a timeout's length, not a render's. Two suspects, each now
with its own trap in the 10 s report: the UI waiting for the shared
tables' lock while the net task holds it through a blocking socket
write (`lock: max wait / max hold`), and a touch-controller I2C read
running into its timeout (`longest read`). If it recurs, the report
names which — and a gap in the report cadence itself would say the
loop task was blocked outright.

**The 30 s freeze, found.** It recurred at 18:18:38 UTC on the same
build — clock advancing in jumps (:38 → :43 → :59), in a transition
with the chart tab — and both occurrences fell inside the twelve
minutes in which the chart was **hidden while the content scrolled**
(20:09–20:21 local). Hiding an object mid-scroll changes the page's
content size; the tabview recomputes its scroll bounds and animation,
and the loop stayed busy in bursts. That behaviour is removed. Then ten
minutes of the user swiping hard — up to 337 pressed samples in a 10 s
window — with the three traps armed: **no stall, reports every 10 s
without a gap, lock max wait 0.8 ms and max hold 0.7 ms, longest touch
read 1.7 ms.** The 231 slow passes are the swipes themselves, two to
four full renders each. The traps stay in the report.

**What a swipe costs now, and why it is accepted:** a full content
render is ~90–106 ms in direct mode — the label grids, or the 120-point
chart, into PSRAM. Without momentum a swipe is two such frames. The
lever left untouched is `LV_DRAW_SW_DRAW_UNIT_CNT` (rendering on both
cores), recorded in m20 as the obvious next thing if it is ever not
enough.

### The final observed soak (2026-09-06, 20:37 local)

The whole evening's changes — XIP, mbedTLS in PSRAM, `RESTART_IN_VSYNC`
back on, the buffer-index fix, the chart, no scroll momentum, the stall
traps — under the eight-phase protocol with the user at the glass, the
deauth included:

| Phase | Observed | The log's side |
|---|---|---|
| 1 Baseline | (not answered — the 60 s window was missed) | — |
| 2 WiFi off | **YES** | sockets down, token fetch failed cleanly |
| 3 WiFi back | **YES** = status came back (see below) | both up by 122 s, token 2 |
| 4, 5 private socket | **YES**, **YES** | back <10 s each, tokens 3, 4 |
| 6 public socket | **YES** | back <10 s |
| 7 Deauth at the AP | **YES** | auto-reconnect, token 5, reconnects 3/4 |
| 8 End | **YES** | — |

**The numbers, against the afternoon's run:**

| | afternoon (mbedTLS internal) | **evening (mbedTLS in PSRAM)** |
|---|---|---|
| largest free block through the run | 65,524–73,716 | **143,348, constant** |
| low-water, worst (WiFi rebuild + deauth) | 52,428 | **172,120** |
| lock max wait / hold | — | 0.6 / 0.5 ms |
| longest touch read | — | 1.9 ms |
| VSYNC gap max | 25.7 ms | 25.9 ms |
| report cadence | no gaps | no gaps (59 reports) |

The product's memory floor rose from 52 KB to 172 KB, and the largest
block **did not move at all** through five token calls, two WiFi
rebuilds and a deauth — the fragmentation that m26 first saw came from
mbedTLS's internal-RAM allocations, and they are gone.

**A protocol defect the observer caught:** phase 3 asked two questions
of opposite polarity behind one Yes/No — "does the status come back?"
(Yes = good) and "does it flicker?" (Yes = bad). The user answered for the
first and said so. Every prompt now carries "(Yes = all as it should
be)" and phrases the negatives as *NO flicker, NO bar*, so one
button has one meaning. Whether the reconnects in this run flickered
was therefore asked once more, separately: **no flicker in 3/8, and the
chart tab unremarkable throughout** — the user's words.

**The last lever, pulled and put back.** `LV_DRAW_SW_DRAW_UNIT_CNT = 2`
(rendering on both cores, which needs `LV_USE_OS = LV_OS_FREERTOS`) was
recorded in m20 as the obvious thing to try if rendering were ever too
slow. Tried after m29, measured against 96 full-content renders during
90 s of the user swiping: **81–111 ms, against 85–106 ms with one
unit** — no gain — for 24 KB of internal RAM (low-water 157,280 against
181,716) and a VSYNC gap that touched 26.6 ms. Reverted. The plausible
reading: a full render into the PSRAM framebuffer is bound by PSRAM
write bandwidth, not by CPU, so a second rasteriser thread shares the
same bottleneck. The ~90 ms swipe frame is what this board does in
direct mode; without momentum it is two frames per swipe, and the
observer called the transitions fluid.

### Tap a pair to chart it; axes; interval from the card (21:07)

- **Tap any row on the Market tab and the chart switches to that pair.**
  The tap only queues the symbol (`net_task::requestChart`); the net
  task — the socket owner — fetches the history (one blocking TLS
  session, a few seconds, the sockets wait), moves the `ohlc`
  subscription (unsubscribing the old one), and the new set is swapped
  in **under the lock only when complete** — the chart keeps the old
  data until then and the title says `loading history…`. The charted
  pair is shown in the accent colour on the Market tab. Measured: four
  fetches in two minutes (ETH, ZEC, BTC, ZEC), 720 candles each, both
  sockets up throughout with heartbeats under a second old, lock max
  wait 1.1 ms, low-water 170,300.
- **Axes**, after the user's remark that a chart without a scale is a
  trend line: five price labels on the five horizontal division lines,
  three time labels under the plot (UTC; dates for spans over three
  days, else date and hour). LVGL 9 draws none of its own.
- **`chart_interval`** on the card (1, 5, 15, 30, 60, 240, 1440; else
  refused at parse time), default 60. 720 candles at 60 = 30 days.

### Display time zone (21:14)

`timezone` on the card, default **Europe/Berlin**. The ESP32 has no
zoneinfo database, so well-known names map to POSIX rules in
`time_sync::zoneRule()` (Berlin, Vienna, Zurich, Amsterdam, Paris,
London, Lisbon, Helsinki, New York, Los Angeles, Tokyo, UTC); anything
else is taken as a POSIX rule verbatim. **Only display changes**: the
status-line clock and the chart's time axis use `localtime()` and show
the zone's abbreviation (`CEST`). Everything internal — the RTC, the
nonce, SNTP, candle times — stays UTC. To make that true, `time_sync`
no longer forces `TZ=UTC0` and no longer uses `mktime()` (which follows
TZ) for the RTC; it converts civil dates with its own days-from-civil
arithmetic, the same one `market` uses for Kraken's ISO stamps.

The user confirmed the local clock (`CEST`) and the chart dates.

### Token backoff and night mode (21:18)

- **Backoff on token-fetch failure.** The private socket's DISCONNECTED
  handler fetched a token on every reconnect — the library's 5 s
  interval — so a revoked key or a long outage meant twelve REST calls
  a minute against Kraken's rate limit. Now 5 s doubling to 5 min,
  reset on success; a socket that connects without a token is dropped
  when the backoff ends so the next DISCONNECTED fetches again. The
  status line shows `next try in N s`.
- **Night mode**, opt-in: `night_from` / `night_to` (local hours) turn
  the display off inside the window; any touch wakes it for 30 s. The
  backlight is on/off only on this board (EXIO2 also drives DISP), so
  there is no dimming. LVGL keeps rendering; the glass shows the current
  buffer the moment DISP returns.

**Backoff, exercised once.** The soak's WiFi-off phase, unattended:
the token fetch at the drop failed — `TLS connect to api.kraken.com
failed (next try in 5 s)` — and after the reconnect the next fetch
succeeded (`tokens 2`), then the scheduled private drop fetched again
(`tokens 3`). The mechanism engaged and released. The *doubling* was not
reached: a 40 s outage produces exactly one DISCONNECTED (the library
retries its connect silently), so one failure. A longer outage, or a
bad key, is what would show 10 s, 20 s, … The three identical lines in
the log are the 10 s report repeating the stored error, not three
attempts — worth knowing when reading it.

### The stale-display stall: a hypothesis with a trap, not yet a proof

The clock-ticks-every-ten-seconds stall returned once more (21:30,
idle, `RESTART_IN_VSYNC=y`) with the firmware presenting a frame a
second and every trap clean — so the setting was not the cause, and
the "restart after switch" of 18:23 was never the mechanism. Read in
`esp_lcd_panel_rgb.c`: the framebuffer switch is latched only when the
bounce refill **wraps** at a frame's end (`bb_fb_index = cur_fb_index`
at `bounce_pos_px >= fb_size`). The per-VSYNC restart resets
`bounce_pos_px` to 0 whenever it is more than two strips from 0 — so if
the frame's *last* strip is refilled after the VSYNC-end event
(position 470 of 480), it is discarded without a wrap and without a
latch, and the restart reproduces the same phase every frame until
something perturbs the timing (a large render — which is why tab
switches "unstuck" it). The RESTART-off path resets on its own missed-
EOF detector in the same situation, which is why both settings stalled.
The bottom band seen earlier would be that discarded last strip.

**This is a hypothesis.** The trap for it: the driver's
`on_frame_buf_complete` fires exactly at the wrap; it is counted and
printed next to VSYNC as `wraps`. In ten minutes after the reboot:
`wraps == vsync` in every window and no stall. A stall with `wraps`
falling behind `vsync` proves it; a stall with them equal disproves it.
It is armed in the product build for the overnight run. The cache
writeback is chunked at 4 KB now, in case it was what delayed the last
refill.

**The trap answered - and disproved the hypothesis.** The stall came
back on the Focus/Alarms build (22:05): clock frozen, Focus tab not
reacting, an alarm the user tapped "did not go away". The counters at
that moment: `wraps == vsync` in every window (8485/8485 ... 9266/9266)
- the bounce refill wrapped and latched on every frame. So the driver
was taking the switch; the wrap hypothesis is dead. What the counters
also showed: **`frames presented 12` at 217 s**, against ~4 flushes a
second in the same run. LVGL flushed dirty areas but the present - tied
to `lv_display_flush_is_last()` - ran only rarely: refresh cycles were
ending without that flag, and LVGL itself swaps its two buffers only on
that flag in direct mode (`lv_refr.c`), so it kept drawing into the
buffer the panel never scanned. The panel was never stale; **the frame
was never presented**. Read in the LVGL 9.5 source, the flag's
bookkeeping looks right (`last_area && last_part`, `last_i` found with a
`break`); why it goes missing is not established.

**The fix does not depend on the flag.** LVGL sends `LV_EVENT_REFR_READY`
at the end of every refresh cycle; `lvgl_port` now presents there
whenever the cycle flushed something and did not present - the buffer
it flushed into is remembered per cycle. Counted as `by-event` next to
`cycles`: in the following 10 minutes `by-event` stayed 0 (the flag
worked throughout), presents tracked cycles (434 of 451; the rest were
cycles with nothing to draw), and the user's tap on the banner was
logged as `acknowledged by touch` with the outputs released. If the flag
goes missing again, `by-event` rises and the panel keeps updating - the
proof and the fix arrive together.

Two things the same episode taught about the banner: a tap must answer
at once (it now hides the banner immediately, not at the next 1 Hz
refresh), and the banner must not hide the clock - it carries the time
itself now, so an observer can always tell a live display from a frozen
one.

### Focus and Alarms tabs (22:00)

- **Focus**: the charted pair (a tap on a Market row picks it), price in
  48 pt, the 24 h change in green or red, bid/ask, and a sparkline of the
  last 24 hours in the same colour, from the chart's history. Redrawn
  only when the data changed.
- **Alarms**: the configured alarms with state, then a 20-entry event
  history - FIRED (red), acknowledged, re-armed - with local time, pair,
  level, output and the price at that moment. In RAM only.
  *(As coded: `alarms` keeps the last 20 events; the tab has eight
  history rows and shows the newest eight.)*
- The user: *"Focus and Alarms look good, tabs big enough."*

**Then the picture changed once more (22:21).** The stall returned on
the first Focus/Alarms build within nine seconds of boot, and this time
the probes were fine-grained enough: `by-event` stayed **0** — the flag
was never missing — and `cycles` stood at **29 after 96 s**. LVGL's
refresh timer runs only when something is invalidated (it pauses on an
empty invalid list, LVGL 9 behaviour; a healthy idle run shows exactly
one cycle per clock tick, `REFR_START == REFR_READY == 10` per window).
So during a stall **the clock label was not being invalidated every
second** while ticker cells still were — the user's "prices pop in, the
clock stays" exactly. That leaves three suspects, now separated by a
per-window probe: the system clock (`time()`), the refresh call count
(`ui::refresh` per window), and the clock text last written. In the ten
minutes after the probe was flashed: 59 windows, `time()` +10 s each,
10 refreshes each, ≥10 cycles each — no stall to read. The probes stay
in the product build; the next stall names its cause.

**Found (22:46): the stall was the serial port.** With the three probes
armed, the next stall read `ui::refresh calls 19` after 239 s — the
one-second routine had run nineteen times in four minutes — and in the
three windows *after* the capture attached, ten per window. Every stall
of the day had ended the moment a serial reader attached; the user saw
it independently ("from 22:46:30 it ticked every second, as if you had
detached something on USB"). The mechanism, from the core's `HWCDC.cpp`:
`tx_timeout_ms = 100`, and every `Serial.write` waits that long for
buffer space while the host counts as connected — DTR held — but is not
reading. The captures here open the port with `-hupcl`, which leaves DTR
asserted after they close. The 10 s report is ~10 writes; with the
buffer full each blocks 100 ms … and with the SLOW PASS lines and the
rest, the loop spent ~9 s of every 10 inside `Serial.printf`. The clock
"ticked every ten seconds" because the *report* ran every ten seconds.
The display, the driver, LVGL's flag: all innocent of this one.

Fix: `Serial.setTxTimeoutMs(0)` in every test's `setup()` *(as coded:
in `m20` through `m29`; the Phase-1 tests `m10`–`m19` do not have it)* —
without a reader, output is dropped, never waited for. A product must not depend
on a serial reader. Verified with no reader attached, by the user (clock
ticking every second for three minutes) and then by the counter:
`ui::refresh calls 284` at 290 s.

**What this reclassifies.** The "stale display" episodes of 18:20,
19:50, 21:30, 22:05 and 22:21 were this. The switch-timing band, the
scroll-momentum stalls, the hide-during-scroll stalls, the XIP flicker
and the label-grid refill starvation each had their own evidence and
stand. `RESTART_IN_VSYNC` was turned back on because builds with it off
"froze" — those were this artefact, so the vendor's setting was never
fairly judged; it goes back off (below). The `by-event` hook and the
wrap counter stay: cheap, and they are what ruled the driver out.

**Closed (23:09): the band and the flicker were the per-VSYNC DMA
restart.** With the serial artefact gone and every counter clean, the
band that returned at 20:52 measured **one fifth of the display width —
exactly one tab**: the tab bar's active-tab mark from the top rows,
repeated at the bottom edge. A frame shifted by a few lines, phase-locked
— what a DMA restart at every VSYNC-end does once it has begun a frame
on a strip still in flight, reproducing the same offset every frame.
`CONFIG_LCD_RGB_RESTART_IN_VSYNC` had been turned back on because builds
with it off "froze" — the serial stalls — so the vendor's setting was
never fairly judged. Set back to `n`, libraries rebuilt, product build
flashed with no reader attached: **the user, after five minutes: clock
ticking, no band, no flicker.** The configuration now matches the
vendor's on every LCD key, plus XIP and mbedTLS in PSRAM.

> **Later state (note added 2026-12-28, read from the code).** `platformio.ini` carries this
final state (`CONFIG_LCD_RGB_RESTART_IN_VSYNC=n`). Two things in the
code were not brought along and are recorded here rather than papered
over. First, `display::presentBuffer()` still calls
`esp_lcd_rgb_panel_restart()` after every buffer switch — the 18:23 fix.
By this document's own reading of the driver ("This time the driver
source was there to read"), with the key off that flag is honoured, so
the product requests one DMA restart per presented frame. Whether that
is wanted in the final configuration was not revisited; both unattended
runs were made with it in place. Second, the comments in
`display_rgb.cpp` (`presentBuffer()`, `onVsync()`) and `display_rgb.h`
(`vsync_front_porch`, `presentBuffer()`) still describe
`RESTART_IN_VSYNC=y` as the setting in force.

**Not verified:** night mode on the glass (the card carries
no window yet); backoff doubling and the bad-key case; the live candle across a
candle boundary; a DST transition; a run of days on the final
configuration (the overnight run starts here, product build on since
21:24).

### The overnight run — 19.5 hours unattended (2026-09-07)

The user, back from work: *"ran a good 18 hours in one go, clock ticks
every second, swipe works, prices are all current."* The board's counters
at 70,065 s (19 h 28 min), read with a serial reader attached only for
the readout:

| | value | what it says |
|---|---|---|
| `ui::refresh calls` | **70,024** | one per second for the whole run — the clock never stalled |
| `frames presented` | 70,238 | ~1/s; `cycles` 72,129; **`by-event` 0** |
| `panel vsync` / `wraps` | **2,734,241 / 2,734,241** | 39.03 Hz × 70,065 s; every frame wrapped |
| VSYNC gap max | 25.6 ms | never a missed frame |
| internal free / largest / low-water | 193,768 / 151,540 / **168,716** | no drift against the 5-minute figures |
| reconnects (market/account) | **5 / 4**, tokens 5 | the network dropped several times overnight; every rebuild automatic, both sockets live at readout (heartbeats 449 / 40 ms) |
| NVS writes | 6 | the nonce blocks for four token calls |
| lock max wait / hold, longest touch read | 0.0 / 0.2 ms, 0.9 ms | traps clean |

**This is the m29 long run.** Everything the day before could only
claim for minutes holds for a night: the heap does not move, the panel
does not miss a frame, the sockets survive real outages and come back
on their own, and the UI refreshes once a second throughout. The live
candle crossed nineteen hour boundaries; the user reports the prices
current (the chart's right-hand time label is the direct check).

**Not verified:** days rather than a night; a DST transition; night
mode on the glass (the card still carries no window); on-glass editing
(the one product item left, its own evening).

### Alarms set on the glass (2026-09-07)

The last product item. On the Alarms tab: a form — the selected pair
(the same selection a Market tap makes for the chart and the Focus
screen; one way to pick a pair), an above/below toggle, a level field
prefilled with the current price, a DO0/DO1 toggle, **+ Add** — then one
row per configured alarm with its state and an **X**, then the history.
A new alarm is armed at once: if the price is already past the level it
fires on the next evaluation, which makes it checkable at a glance.

**Persistence in its own file.** Device-set alarms are written to
`/sd/alarms.conf` (same `alarm = …` syntax, same parser), loaded after
`kraken.conf` at boot. The device **never writes `kraken.conf`**; alarms
that came from it are shown greyed with no X — the card stays the source
for what a person typed. The card is mounted for the write and released
again; nothing reads the expander inputs meanwhile (the m16 hazard).
Deleting has no confirmation dialog: an alarm is re-set in five seconds,
and a dialog on 4.3" costs more than it protects.

**Verified by the user's photos, first try:** ZEC/EUR below 996.20
prefilled, saved, **fired within a second** (red row, banner with the
clock), **acknowledged by tap**, both events in the history, the X
present. Two layout faults from the same photos: the number pad had been
created inside the tab page, where its height collapsed to an 8 px
sliver — it is on the screen now, absolute, 800×220 at the bottom; and
the `saved:` message overlapped the first alarm row — respaced, and the
page's scrollbar turned off.

**The number pad, third attempt, with the reason.** Moving it to the
screen did not help; the trace did: `shown at 0,520 size 800x220` —
below the 480-line panel. `lv_keyboard` aligns itself `BOTTOM_MID` on
creation, and a `set_pos()` after that is an *offset from the
alignment*: 260 + 260 = 520. The 8 px sliver in the first photo was the
same object inside the tab page. Fixed by aligning, not positioning.
Confirmed on a webcam the user pointed at the panel: the pad across the
bottom half, digits, point, check and delete, over the alarm list.

**Persistence, seen.** Reset by reflash; boot log `alarms loaded: 1`;
the webcam then showed the Market tab live and the banner `BTC/EUR above
67953.00 (DO0) - tap to acknowledge 19:05:49` — the alarm came back from
`alarms.conf` and, the price still being above the level, fired at once,
as designed.

**Not verified:** typing into the field through the pad (the user's
fingers); more than one device alarm in the file.

### Boot screen and the hidden status screen (2026-09-07, evening)

Two wishes from the user, neither about correctness.

**Boot screen — with graphics, after a text-only draft was rejected as
boring.** `src/app/boot.{h,cpp}`: its own LVGL screen. A price line
*draws itself* left to right over 1.6 s (a fixed synthetic curve — the
real history is not there yet at that point; revealed by flipping points
from `LV_CHART_POINT_NONE` to their value under an external array, which
is cheaper than changing the point count), the title and the build
revision under it, then one dot per bring-up stage — card, display,
wifi, time, history, market, account — grey → accent while running →
green done / red failed (with the reason under the row) / muted
skipped, and a progress bar. When the sockets are live, or at a
deadline (30 s with the network, 3–4 s when bring-up failed or in the
isolation build), it **cross-fades** into the product screen and is
deleted. `ui::begin(fiat, load)` therefore builds the UI on its own
screen without loading it; every other env keeps the default `load`.

The blocking waits in `net_wifi::begin()` and `time_sync::syncSntp()`
took `delay(50)` — nothing would have animated for up to 35 s. Both now
take an optional wait hook (`setWaitHook`), which the product sets to
"one LVGL handler pass and 5 ms" for the duration of the boot screen
and clears when it finishes. The driver behaviour without a hook is
unchanged.

**Seen on the webcam at 2 fps** (reflash 19:22): line drawing in,
`wifi: wlan` → `history: BTC/EUR` → `market: ws.kraken.com` → `account:
balances subscribed`, bar filling by stage, the fade frame with both
screens visible, then the Market tab with the alarm banner. The done
and running dot colours are hard to tell apart on the camera — it
saturates the light dots — but the running dot reads bluish next to the
others. Not checked on the glass by eye yet.

**Hidden status screen.** Hold a finger ~5 s on a tab-bar button and a
full-screen panel on the top layer opens; a tap anywhere closes it. It
is what the 10-s serial report says, for the days the cable is not
plugged in: build revision and date, uptime, internal heap free / largest
/ low-water, PSRAM free, time source and local clock, panel pclk /
vsync / fb-complete / max gap, LVGL presents / cycles / by-event /
timeouts / flushes, touch polls / pressed / last point / longest read,
UI refresh calls; WiFi state / IP / RSSI, both sockets with heartbeat
age and reconnects, tokens fetched and the last account error, history
symbol and depth, alarms count / armed / fired and the two DO states,
nonce NVS writes, lock max wait / hold. Refreshed with the 1 Hz UI
refresh. **No secrets and no balances** — the same rule as the serial
log. The counters that the serial report resets (gap, touch, lock) are
"since the last report", and the screen says so.

Mechanics worth recording: the tab buttons do not bubble events, so the
handler sits on each button; LVGL's own long-press fires at 400 ms, so
the 5 s is counted from `PRESSED` on the `LONG_PRESSED_REPEAT` events;
and on opening, `lv_indev_wait_release()` swallows the release, or the
button under the finger would still switch tabs.

**Build revision on the device.** `build_info.py` (PlatformIO
pre-script on `m27_ui` and everything that extends it) writes
`include/build_info.h` from `git rev-parse` (`+` when the tree is
dirty) and the commit date; written only when the content changes, so
only the two translation units that include it recompile. The header
is gitignored.

**Seen on the webcam (19:34, 19:36):** the user held a tab and the
status screen was open — build `fe04e5492`, uptime, heap, both sockets
up with heartbeat ages, 720 candles, the fired alarm with DO0 ON, lock
figures. The 14 pt first cut filled only the top half and was hard to
read on the camera; now 20 pt, two columns, and the history line
shortened so it does not wrap.

**Tap-to-close confirmed by the user** ("all looks good to me",
19:40) after the 20 pt build. **Not verified:** the failed-stage path of
the boot screen (red dot, 4 s, then the UI) — coded, not provoked.

### The card is read once (settled 2026-09-07)

`kraken.conf` and `alarms.conf` are read at boot and the card is
unmounted at once; the only later touch is the short mount to write
`alarms.conf` after an on-glass add or delete (which fails cleanly with
the card pulled — the alarm stays armed in RAM, the Alarms tab shows the
error, and it is gone at the next boot). The socket has no card-detect
line (Phase 0), so insertion is invisible. **A changed watchlist takes a
reset**, by the user's decision — polling the slot and rebuilding the
subscriptions live was offered and declined ("reset reicht mir").

> **Superseded by m31 (2026-12-31).** Settings live in NVS and a
configured device does not touch the card at boot. A changed watchlist
applying without a reset: done in m33, on the glass.

### The second unattended run — 21.7 hours (2026-09-08)

The build with the boot and status screens (`cc7b822`, flashed
2026-09-07 19:37) ran until the user looked again the next afternoon:
"all stable in my eyes". The serial report at 17:17 CEST, read
without touching the board:

| figure | value |
|---|---|
| uptime | 77,980 s |
| ui::refresh calls | 77,935 (one per second of uptime — the clock never stalled) |
| internal heap free / largest / low-water | 192,608 / 139,252 / 167,944 |
| panel vsync == fb-complete wraps | 3,043,125 == 3,043,125 |
| presents / cycles / by-event / vsync timeouts | 78,065 / 79,945 / 0 / 0 |
| max vsync gap | 25.6 ms (one frame period) |
| sockets | market up, account up; reconnects 4 public / 3 private, tokens 4 |
| nonce NVS writes | 5 |
| lock max wait / hold | 0.0 / 0.4 ms |
| handler | max 21 ms per pass over the last window |

The heap low-water is a little below the first run's 168,716 (the
status screen and the boot screen's transient objects), and stable over
the day. The webcam was not connected this time; the glass is the
user's word.

### The coin cell, fitted and proven (2026-09-09)

The user fitted a CR927. The product now seeds the clock from the RTC
**before** the network (it needs none; with a good cell the clock is
right from the first second, WiFi or not) and shows the result on the
boot screen's time stage and in the log.

The proof was a power cut, not a reset — a reset leaves the 3.3 V rail
up and says nothing about the cell. The user pulled USB for 39.5 s (a
port watcher timed the gap and caught the boot as the port came back):

```
time seed: RTC 2026-09-09 17:21:19 UTC
clock probe: time() 1788974488, millis 10001, status shows '19:21:28 CEST'
```

The seed and the SNTP-corrected clock ten seconds later agree to the
second, so the RTC ran through the cut and kept the time it had been
given at the previous sync. Before the cell (m23, "strom war weg") the
same boot reported the oscillator stopped and waited for SNTP.

Also seen in these boots: `alarms loaded: 2 (0 from kraken.conf)` — two
device alarms from `alarms.conf`, the case listed as unverified under
"Alarms set on the glass".

### Read from the code, never recorded above (2026-12-28)

A documentation pass compared this file with the source at commit
`cca6c18`. Besides the "Later state" notes placed where they belong, it
found behaviour that no section describes. **None of this was tested on
hardware for this entry; it is what the code says.**

- **Limits.** `market` holds 16 symbols — watchlist, valuation pairs and
  alarm pairs together — and the Market tab shows the first 8 in the
  order they were added. `account` holds 16 assets; the Portfolio tab
  shows the first 8, **and the total is summed over the rows shown**,
  so a ninth asset is neither listed nor counted and nothing says so.
  (Changed the same day: see "Boot retry and the Portfolio total"
  below.)
  `config_store` takes 8 `watch` lines and 8 alarms (card and device
  together).
- **Valuation pairs are added once**, when the first balances snapshot
  arrives. A balances *update* for an asset that was not in the snapshot
  is ignored (`account.cpp`, `applyUpdate()`); a later snapshot (after a
  reconnect) can bring a new asset, but no valuation pair is added for
  it, so unless its pair is tracked anyway it shows `-` until the next
  reset. (Changed the same day for `m28_alarms`: see "Assets acquired
  while running".)
- **Prices are formatted with two decimals** throughout the UI, and
  `alarms.conf` stores levels with two decimals. A pair priced below a
  cent is not usable as it stands.
- **`history::restPair()` maps only `BTC` → `XBT`.** Whether Kraken's
  REST `OHLC` accepts the WebSocket name of every other asset was not
  checked.
- **Config parsing.** Comments are whole lines only — a `#` after a
  value becomes part of the value. The alarm's output word is matched
  against `do1` exactly; anything else, including `DO1` or `do2`,
  selects DO0 without an error (changed the same day: see "The alarm's
  output word is checked" below). `night_from`/`night_to` are parsed with
  `atoi()`, so a non-number reads as hour 0; with only one of the two
  set, night mode is silently off. A bad line in `alarms.conf` is
  reported on serial only, and the alarms read before it are kept.
- **Night mode's wake.** The touch that wakes the display is also
  delivered to LVGL and acts on whatever is under the finger. The wake
  is detected from a counter that the 10 s serial report resets, so a
  wake lasts between 30 and about 40 s.
- **The status line's "alarms N armed"** is the alarm count minus the
  fired ones, so acknowledged alarms are counted as armed there. The
  hidden status screen counts ARMED properly.
- **The boot banner on serial says `m27 UI`** in `m28_alarms` and
  `m29_soak` as well.
- **The "Neu:" label** in front of the Alarms form is the one German
  string in an otherwise English UI (the m29 observation prompts are
  German on purpose).
- **Environments.** The RTC seed before the network and the boot screen
  exist in `m28_alarms` only. `default_envs` is still `m10_skeleton`.

### The alarm's output word is checked (2026-12-28)

**Built for `m28_alarms`, `m27_ui` and `m29_soak`; the parser was run on
the host (glibc) against 16 alarm lines and two files; one refusal was
then seen on the board (below).**

`parseAlarm()` in `drivers/config_store.cpp` compared the fourth word
with `do1` and took everything else as DO0. `DO1` and `do2` therefore
drove DO0, and `alarm = BTC/EUR above 60000,5` became "above 60000 on
DO0", because `%f` stopped at the comma and `,5` was read as the output.
A wrong relay is the one thing an alarm line must not do quietly.

Now:

- `do0` and `do1` are accepted **in any case** (`DO1`, `Do1`). The
  glass, the serial report and this document all write `DO0`/`DO1`, so
  upper case is what a person copies; it cannot mean anything else, so
  accepting it costs nothing. Only the output word is treated this way:
  `above`/`below` stay lower case, and a wrong one was already refused
  by name.
- No fourth word still means DO0.
- Anything else is refused: `alarm output must be 'do0' or 'do1', got
  'do2'`.
- Text after the output is refused too: `alarm has text after the
  output 'do1'`. Before, it was ignored. This is the same rule as
  everywhere in the file - a `#` after a value is not a comment - and it
  catches `do1 # siren` and a second output word. **A card whose alarm
  lines carry a trailing remark loaded until now and is refused from
  here on.**

What a refusal does to the file depends on which file it is:

- **`kraken.conf`:** the whole file is rejected, as for every other bad
  line, with `line N: ...`. Nothing from it is used, so the device does
  not start its network.
- **`alarms.conf`:** reading stops at the bad line. The alarms before it
  are kept, the ones after it are not read, and the message - now with
  file and line, `/sd/alarms.conf line 2: ...` - goes to serial once at
  boot. Nothing on the glass says so. **Not changed here, and a hazard:**
  the next alarm added or deleted on the Alarms tab rewrites
  `alarms.conf` from memory, which drops the unread lines for good.

`alarms.conf` as the device has written it so far still loads: `save()`
in `app/alarms.cpp` writes `alarm = <pair> <above|below> <level with two
decimals> do<0|1>` and nothing after it, the output masked to one bit.
Checked on the host with lines produced by the same format string. A
file edited by hand is held to the rules above.

**Measured on hardware (2026-12-28):** with `alarm = BTC/EUR above 1 do2`
appended to `kraken.conf` as line 37, the glass and serial read `line 37:
alarm output must be 'do0' or 'do1', got 'do2'`. The two alarms the
device had written to `alarms.conf` still load.

**Not verified on hardware:** upper-case `DO1` driving DO1, text after
the output, a refused line in `alarms.conf`.

### Boot retry and the Portfolio total (2026-12-28)

Two faults found by the documentation pass above, fixed in the code.
**Built for `m28_alarms`, `m27_ui` and `m29_soak`, and the changed logic
run on the host against stubs. The WiFi retry was then verified on the
board the same evening; see "Measured on hardware" at the end of this
section for what that covers and what it does not.**

**1. A network failure at boot was final.** `run()` in
`tests/m28_alarms/main.cpp` returned when `net_wifi::begin()` (20 s),
`time_sync::syncSntp()` (15 s) or `nonce::begin()` failed; the net task
never started and nothing tried again. After a power cut the router is
slower than this board, so the usual way to meet this was the ordinary
one.

What it does now:

- The first attempt is unchanged: blocking, with the boot screen pumped
  through the wait hooks. A WiFi or SNTP timeout turns the stage red as
  before, the boot screen hands over to the UI 4 s later as before, and
  a small state machine (`NetBoot`: `Wifi` → `Sntp` → `Up`, or `Dead`)
  is armed. It is stepped once a second from `loop()`, before
  `ui::refresh()`, and never blocks, so LVGL, touch, the clock, night
  mode and the alarm outputs carry on.
- `Wifi`: waits for `net_wifi::connected()`. The Arduino core
  reconnects by itself after most disconnect reasons, "AP not found"
  among them (read in `libraries/WiFi/src/STA.cpp` of the installed
  core, **not measured**), so in the usual case the radio is already
  searching. As a fallback for the reasons the core gives up on, the
  connect is restarted (`net_wifi::start()`, the non-blocking half of
  `begin()`) after 15 s, then 30 s, 60 s, and every 120 s. The restart
  is skipped while the station is associated and waiting for a lease:
  the core's `connect(ssid, …)` disconnects an associated station first.
- `Sntp`: `time_sync::startSntp()` once when the lease arrives, then
  `pollSntp()` each second; the client is restarted on the same
  15/30/60/120 s schedule. A sync that arrives after the first attempt's
  15 s ran out is picked up without a restart — the client was still
  running. If WiFi drops again here, back to `Wifi`.
- Then `startNetStack()`, the tail of the old `run()` moved into a
  function: nonce store, chart selection, net task. It is called from
  exactly one of two places — `run()` if the first attempt succeeded,
  otherwise the state machine — and always leaves the state at `Up` or
  `Dead`, and the state machine only acts in `Wifi` and `Sntp`. That is
  what makes it run once. From `Up` on, a later WiFi or socket loss is
  the old m29 recovery path; this code is no longer involved.
- On the glass: the status line carries the state in brackets after the
  wifi field — `wifi DOWN (retrying, next restart in 42 s)`, `wifi ok
  (no time yet, SNTP restart in 12 s)` — and nothing once it is up. On
  serial the same text is reprinted in the 10 s report as `[net] …`,
  and `[state]` reads `ok, network not up yet`. A retryable failure no
  longer latches `[state] FAIL`.

What is deliberately not retried:

- **No `wifi_ssid`.** A configuration error; the card is read once.
  Status line: `wifi DOWN (not configured on the card)`.
- **`nonce::begin()`.** Every way it fails is local flash — NVS init,
  open, read, write. A router coming back changes none of them; each
  attempt that reaches `store()` is a flash write; and a second call
  after `nvs_open()` succeeded and a later step failed leaks the first
  handle. So it stays final, as it was, but now says so on the glass:
  `(stopped: nonce store failed, needs a reset)`. Not done, and worth a
  decision: with no nonce the public market feed could still run; the
  code stops everything, as before.
- **`net_task::begin()`** returning false (no memory for the stack).
  Final as before, with its own note.

What calling things twice does, since the retry depends on it:
`WiFi.mode()`/`WiFi.begin()` register the core's handlers and create
the netif once (guarded by null checks in the core) and otherwise set
the station config and call `esp_wifi_connect()`. `startSntp()` calls
`esp_sntp_stop()` before `esp_sntp_init()`, so there is one client. The
RTC is written once per `startSntp()`, at the first `pollSntp()` that
sees the sync. `boot::stage()` now counts a stage once for the progress
bar even when it is reported failed and later ok. The wait hooks are
not used by the retry; they are cleared at the boot hand-over as before.

Shared code touched: `drivers/net_wifi` (`start()`, `associated()`;
`begin()` is `start()` plus the old wait), `drivers/time_sync`
(`startSntp()`, `pollSntp()`; `syncSntp()` is the two around the old
wait), `app/boot` (the bar count), `app/ui` (`setNetNote()`; with no
note the status line is byte for byte what it was). `m27_ui` and
`m29_soak` have their own `main.cpp`, call none of the new functions
and still stop at a boot network failure; the fix was not ported.

**2. The Portfolio total stopped at the eighth asset.** The sum ran
inside the loop over the 8 rows. Now `sumPortfolio()` in `app/ui.cpp`
runs over all `account::count()` assets and the row loop only draws.
The total line became

```
Total  1234.56 EUR   +3 more   (2 not in total)
```

`+N more`: assets without a row. `(N not in total)`: assets that are
not in the sum, wherever they are — it replaces `(some assets
unpriced)`, because with hidden rows "some" could not be checked
against the screen. Three more ways the total could be wrong without
saying so, closed in the same change:

- A ticker update without a numeric `last` parses as 0 and marked the
  asset priced at 0. A price now has to be above 0 to count.
- `account` holds 16 assets and dropped the rest of a snapshot without
  a trace. It now counts them (`account::dropped()`), and the total
  adds them to both `+N more` and `(N not in total)`.
- The market table holds 16 pairs. A valuation pair that does not fit
  was already shown as unpriced (`market::find()` returns nothing), but
  only for the rows on screen, and the serial line counted it as
  "added". It is now in the count on the glass, and the serial line
  says how many pairs were refused.

**Measured on hardware (2026-12-28, `m28_alarms`).** The board was
blocked and unblocked as a client at the UniFi controller; the router
stayed on. The user watched the glass, the serial log was recorded.

- **Normal boot:** market, account and history up within 10 s of
  start, `[state] ok`.
- **Boot while blocked, 150 s:** the WiFi stage turned red after the
  20 s timeout and the UI came up. Clock and touch kept working and the
  retry note fitted the status line (user). Connect restarts were logged
  15 s and 45 s after the failure. 3 s after the unblock WiFi was up,
  about 95 s before our next restart was due - so the core does keep trying
  between the restarts. SNTP followed 3 s later, then history, market
  and account, without a reset; the note disappeared (user). Internal
  heap low-water 175 KB, the same as in the normal boot.
- **Blocked for 75 s while running:** status line `wifi DOWN` without a
  note, clock running (user). The market feed was back within 12 s of
  the unblock and the account within 22 s; token backoff was seen
  doubling 5, 10, 20, 40 s.

A block is not a missing router: the access point is visible and
refuses the board. "AP not found" at boot was not tested.

**Not verified on hardware:** a boot with the AP absent; the SNTP retry
(lease but no internet); what a restart does when it lands mid-scan; the
status line's width with the note and an account error at once (776 px,
clipped at the end, so `alarms N armed` goes first); the total line's width on the glass (estimated from
the font's advance widths: 728 px of 788 for a nine-digit total with
both notes; a seven-letter fiat would run about 15 px over and clip);
an account with more than 8, and more than 16, assets (the test account
holds 2).

**3. The total was never on the glass (found by the user, same day).**
The total label sat below the header and 8 rows, at y = 384 of a tab that
is 388 px high and does not scroll, so at most its top 4 px were inside.
It had been there since the tables became label grids (`8dfb361`,
2026-09-06); every statement above about the total line describes text
nobody had seen. The Portfolio now shows 7 rows and the total at y = 342;
`+N more` counts from the eighth asset on. A `static_assert` ties the
position to the tab height. The Market tab keeps 8 rows. Seen on the
device by the user after the fix.

**Left as it is:** prices that are stale because the market socket is
down still count in the total — the status line says `market down` or
`stale`, the total does not. Valuation pairs are still added once, at
the first snapshot (no longer: see "Assets acquired while running").

### No card, no file, a refused file: said on the glass (2026-12-28)

**Built for `m28_alarms`, `m27_ui` and `m29_soak`; `config_store` was run
on the host against 12 cases. Two of the three screens were then seen on
the panel (below).**

In `m28_alarms`, `run()` returned before `display::begin()` when the card
did not mount, `kraken.conf` was missing or a line was refused. The panel
stayed dark and the reason was printed once on serial. `loop()` then ran
its whole body - `ui::refresh()`, the alarm pass - over modules that had
never been set up; what that did on the board was never recorded.

What it does now:

- Display, touch and LVGL come up whether or not there is a
  configuration. Then, instead of the boot screen, a screen that stays
  (`boot::halt()`): build revision, one red headline, the reason, what
  to do. Three cases:
  - **`No microSD card answered`** - the mount failed. There is no
    card-detect line, so no card, a badly seated one and one that is not
    FAT look the same, and the text says so.
  - **`No kraken.conf on the card`** - the card mounted, the file is not
    there (`ENOENT`).
  - **`kraken.conf was not accepted`** - with `config_store`'s message,
    `line N: ...`, or `cannot open ...` for a read error.
  Each ends with: fix the card, then press RESET or cycle the power. The
  card is still read once.
- **A missing file stops like a refused one.** `config_store.h` called a
  missing file "a normal state, not a failure", because the public feed
  needs no API key. True of the key, not of the file: the WiFi
  credentials are in it, so without it there is no network and no feed.
  The alternative - the empty UI with `wifi DOWN (not configured on the
  card)` - is the same dead end with less explanation, and it would put
  the Alarms form in reach of a card whose files were not read. (A file
  that loads but names no `wifi_ssid` still gets that empty UI; not
  changed.)
- **Nothing else runs in that state.** `loop()` pumps LVGL, reprints
  `[state] STOPPED - <reason>` every 10 s, and returns. No UI, so no
  on-glass alarm editing: `alarms.conf` is not read (as before) and
  cannot be written. No alarm evaluation; DO0/DO1 stay as
  `ch422g::begin()` leaves them, released. No network. No night mode, so
  the message is not switched off at night. The same guard covers the
  stops that cannot reach the glass (bus/expander/RTC, display or touch,
  LVGL): serial only, but reprinted, and `loop()` no longer touches the
  UI there.

Two faults in `config_store` that the screen would have made worse:

- **A refused file was used in part.** `load()` filled `values()` line
  by line and on a bad line wiped only the three secrets: SSID,
  watchlist, alarms, fiat and the night hours read up to that line
  stayed. Nothing used them only because `run()` returned. Now a refused
  load leaves the built-in defaults (no SSID, no credentials, no pairs,
  no alarms, night mode off), and so does a boot without a card, where
  `load()` is never called - before, that was an all-zero struct with an
  empty fiat and time zone.
- **The "unknown key" message could print a secret.** The key is the
  text before the first `=`. With the `=` forgotten on the `api_secret`
  line, that text is `api_secret <the secret>` up to the base64 padding,
  and the message quoted it: the whole private key on serial. It is no
  longer quoted (`line N: unknown key (the word before '=' is not one
  this file knows)`). What `lastError()` can still quote from a line:
  one word of an `alarm = ...` line, 15 characters at most. A line
  without any `=` was and is reported by number only.

Host test: nine refused files, each with a real-looking secret before
the bad line - forgotten `=`, `:` for `=`, the secret alone on a line,
too long, a key typo, a bad alarm or interval after it. After each:
`values()` equal to the defaults byte for byte, no four-character piece
of the secret or the WiFi password in the message. The same test against
the parser before this change fails all nine on the leftover values and
four of them on the message.

**Measured on hardware (2026-12-28):** without a card, `No microSD card
answered` with the fallback sentence, so `sdcard::lastError()` is indeed
empty there; with a bad line 37, `kraken.conf was not accepted` with the
line number. Both legible and complete on the glass (user), both
repeated on serial. The recorded serial logs of the day were searched
for pieces of the API key, the secret and the WiFi password: none.

**Not verified on hardware:** the third case, a card without
`kraken.conf`; touch and LVGL idling on that screen for hours. A line longer than 255
characters is still read as two lines, with the line numbers after it
off by one; not changed. `m27_ui` and `m29_soak` have their own
`main.cpp` and still stop dark; they get the two `config_store` changes
only.

### Arduino core 3.3.13, versions pinned (2026-12-28)

From core 3.3.11 / IDF 5.5.5 to 3.3.13 / IDF 5.5.6 (pioarduino
55.03.313). The platform URL was `stable`, which moves: since 2026-11-19
it delivers core 4.0.0 on IDF 6.1, so a fresh install would have changed
the major version unasked. It now names the release, and LVGL is pinned
exactly instead of `^9.5.0`. The new platform needs PlatformIO Core 6.2.

**Measured on hardware, `m28_alarms`:** market and account live within
20 s of boot; VSYNC gap max 25.6 ms, no VSYNC timeouts and no writeback
failures, as before; internal heap low-water 195 KB. Blocked at the UniFi
controller for 75 s while running: market back within 14 s of the
unblock, the account within about 20 s. No flicker and no loss of speed
seen (user, some minutes). The core's reconnect logic in `STA.cpp` is
unchanged between the two versions, so the blocked boot was not repeated.

**Not verified:** a run of hours or days on this core.

**Seen on the way, not new:** a chart requested by a tap is fetched
once. If that fails (no network), it is not retried; tap the pair again
(since then the glass says so: "The chart says that it is loading").

### LVGL 9.6.1 (2026-12-28)

From 9.5.0. `LV_COLOR_DEPTH 16` became `LV_COLOR_FORMAT_DEFAULT
LV_COLOR_FORMAT_RGB565`, and the assert handler (restart instead of a
silent spin) moved to `include/lv_assert_handler.h`. The version numbers
in the sections above are those of their time.

**Measured on hardware, `m28_alarms`:** VSYNC gap max 25.6 ms, no VSYNC
timeouts, no writeback failures; first full UI pass 271 ms against 311 ms
before. All five tabs, chart, number pad and status screen look and work
as before, no flicker (user, some minutes).

**Not verified:** a long run. Still used although 9.6 deprecates them:
`lv_obj_add_flag()`/`lv_obj_remove_flag()`, `LV_MEM_POOL_EXPAND_SIZE`, the
calendar month names.

### Arduino core 4.0.0 (2026-12-29)

From core 3.3.13 / IDF 5.5.6 to 4.0.0 / IDF 6.1.1 (pioarduino 61.04.00).
Two changes were needed: `display_rgb.cpp` and `kraken_rest.cpp` moved to
the new IDF interfaces, and mbedTLS allocates through plain malloc,
because the old key made the board boot-loop (`platformio.ini` says why).

**Measured on hardware, firmware 0046abc, 09:29 to 19:02 CET:** no reset,
no reconnect on either socket, no VSYNC timeout, no writeback failure,
VSYNC gap max 25.8 ms. Internal heap free 200 KB from the first hour to
the last, low-water 183 KB. The user, at the end: stable. The
`m24_rest_sign` self-test passed, with a live Balance call.

**Not verified:** a run of several days, and recovery after the network
drops while running (nothing dropped during this run).

### Release v1.0.0 (2026-12-29)

The first release, tagged on c6d3d26. The CI build of that commit was
flashed with the update file at 0x10000: boots once, both sockets up,
internal heap free 200 KB, no VSYNC timeout and no writeback failure in
the first 70 s. The user, at the glass: the clock runs, no flicker, touch
works. The code is the one of the 9.5 hour run
above; since then only the revision string changed.

**Not verified:** the factory file on an empty board, and the files the
tag itself built (same commit, built again).

### History rewritten, licence added (2026-12-29)

In preparation for a public repository. Datasheets, schematic and vendor
code moved to the private repository `kraken-display-docs`, because most
of them may not be redistributed; the build output `managed_components/`
is no longer tracked. Both were also removed from the history, so **every
commit has a new number**. This file keeps the old ones, because they are
what the devices showed and the logs contain:

| In this file | Commit now |
|---|---|
| `8dfb361` | `28ce3ba6a` |
| `cc7b822` | `f951db243` |
| `fe04e5492` | `e59c64e0e` |
| `cca6c18` | `e4be4ca06` |
| `0046abc` | `cc852a9a2` |
| `c6d3d26` (release v1.0.0) | `19b0843fe` |

The release v1.0.0 was withdrawn with its files: its revision string names
a commit that no longer exists here, and it came without the licence texts
of the libraries. The project is MIT licensed (`LICENSE`); the firmware's
libraries are listed in `THIRD-PARTY-LICENSES.txt`.

### One place for credentials (2026-12-29, after v1.0.1)

`include/secrets.h` is gone. `m21_wifi_tls`, `m23_time_nonce` and
`m25_ws_public` read the WiFi credentials from `/kraken.conf` like the
product, and stop with the reason if the card or the file is missing.
The message of `net_wifi` for a missing SSID names the file too. m21
reads the card before the display starts and reports its heap cost as
its own stage, so the figures of later stages stay comparable.

**Not verified:** none of the three has run on the board since the
change; they compile.

### Release v1.0.1 (2026-12-29)

Tagged on 9161839; the program is the one of v1.0.0, only the revision
string differs. The CI build of that commit was flashed with the update
file at 0x10000: boots once, both sockets up, internal heap free 200 KB,
no VSYNC timeout and no writeback failure in the first 70 s. The user, at
the glass: fine (clock, picture, touch, revision on the status screen).

**Not verified:** the factory file on an empty board, and the files the
tag itself built (same commit, built again).

### The chart says that it is loading (2026-12-28)

Reported by the user: after a tap on another pair the Chart tab opened on
the old curve with no sign of work, "as if it were broken". Three causes:
`history::loading()` turned true only after the TLS connect, which is most
of the wait; the 10 s limit meant for live candles also held back a newly
loaded pair; a failed load was reported on serial only.

`net_task` now keeps the state of the last chart request (`chartLoad()`:
`Idle`, `Loading`, `Failed`) from the moment of the tap. On the tap the UI
hides the series and the axis labels and shows `Loading <pair> ...` over
the plot, with `waiting for the network` when WiFi is down, or `<pair>
could not be loaded. Tap the pair in Market to try again.` The chart
object itself is not hidden: that is what once stalled the tab change. A
new pair is drawn at the next refresh (1 s). A failed load is still not
repeated by itself, on purpose: each attempt blocks the net task, and so
both sockets, for seconds.

**Seen on hardware (user):** the message on a tap, two pairs tapped in
quick succession ending on the last one, the charted pair tapped again.
**Not seen on hardware:** the failure text and the network line.

### Explicitly out of scope

Trading of any kind. Withdrawals. Futures and margin. CAN and RS485 —
their Phase-1 drivers stay in the tree, unused. Battery percentage: the
board has no telemetry for it (see "No battery telemetry").

### Assets acquired while running (2026-12-28)

**Built for `m28_alarms`, `m27_ui` and `m29_soak`; the account table was
run on the host against Kraken-shaped messages (21 checks). No new asset
has been seen by this code: the test account holds 2 assets and nothing
was bought.**

Two things kept a new asset off the glass until a reset.
`account.cpp`, `applyUpdate()` looked the asset up in the table the
snapshot had filled and did nothing when it was not there. And `loop()`
in `tests/m28_alarms/main.cpp` asked for the valuation pairs once, after
the first snapshot (`g_valuation_added`), so an asset that first showed
up in the snapshot after a reconnect had a row and no price.

What it does now:

- **An update for an asset the table does not have adds it**, if its
  balance is above 0 and there is room. A balance of 0 for an unknown
  asset makes no row (bought and sold again). An asset already in the
  table that goes to 0 keeps its row, at 0; whether the next snapshot
  still lists it is Kraken's choice.
- **`account::assetsVersion()`** counts up at every snapshot and at
  every asset added by an update. `loop()` compares it with the version
  it last acted on and, when it differs, takes the lock, copies the
  wanted `<ASSET>/<fiat>` pairs, releases it and calls
  `market::addSymbol()` for each - which is idempotent and only queues;
  the net task sends the subscribe, as before. So the pairs follow the
  first snapshot, every later snapshot, and every new asset.
- The Portfolio needed no change: `ui::refreshPortfolio()` reads the
  table every second, so the row, the price once the ticker answers,
  and the total follow.

What was checked on the way:

- **`MAX_ASSETS` and `dropped()`.** With the table full, a new asset is
  counted in `dropped()`, so the total says `+1 more (1 not in total)`
  instead of looking exact. Updates name an asset on every transaction,
  so the count would grow with each trade; `account` now keeps the names
  of the dropped assets (16 of them) and counts each once - including
  those a snapshot dropped, which a later update must not count again.
  Past 16 remembered names a snapshot still counts every asset (it
  lists each once) and an update counts nothing: for an account of more
  than 32 assets `dropped()` can be short by the ones bought since the
  last snapshot.
- **The 16-pair market table.** A refused pair is not retried on a
  timer: pairs are asked for only when the version changes, i.e. per
  snapshot and per new asset. One serial line each time, with how many
  were refused. An asset that does not fit in the account table changes
  no version, so its trades cause neither a retry nor a line.
- **Names.** The table keeps 11 characters of an asset name. The lookup
  compared the uncut name with the cut one, which only meant "ignored"
  while unknown assets were ignored; with the append it would have
  added a new row per update. Names are cut once, before every
  comparison.
- **Locking.** Table writes are under `net_task::Lock` on the net task,
  as before. `loop()` read `account::count()`/`at()` through
  `ui::valuationSymbols()` without the lock while a snapshot could be
  rewriting the table; once per boot that went unnoticed, repeated it
  would not, so the copy is now under the lock. The version is read
  once without it, as the cheap test for "anything to do".
- **What "balance" means.** Kraken's description of the v2 `balances`
  channel (docs.kraken.com, read 2026-12-28): a snapshot item has
  `balance`, "the total amount of asset held across all wallet types",
  and a `wallets` list; an update is a list of ledger entries, each
  with `amount` (the change), `wallet_type`/`wallet_id`, and `balance`,
  "the total amount of this asset held in account". So `balance`
  replaces the held figure and the wallet fields are not read - what
  the code already assumed. **The documentation's examples are all spot
  wallet; whether an entry for an earn wallet carries the account total
  or that wallet's balance was not seen.** If the latter, an asset
  split over wallets shows one wallet's figure until the next snapshot.
  One thing changed here: an update entry without a numeric `balance`
  was read as 0 and emptied the asset on the glass; it is now skipped.
  The documentation does not say whether a snapshot lists assets with a
  zero balance; the code shows what it is given.

Serial carries counts only (`assets changed: 3 held (0 more than the
table holds), 2 valuation pair(s) wanted, 0 refused`), never a name's
balance.

**Measured on hardware (2026-12-28):** `assets changed: 2 held` at boot,
and again with the snapshot after a 75 s WiFi block; both assets stayed
priced (user). The account came back 88 s after the unblock, the wait
being the token backoff.

**Not verified on hardware:** a real purchase, the row and
price appearing, the subscribe going out for a pair queued while the
socket is up (the path alarms already use), a reconnect snapshot with a
new asset. **Not ported:** `m27_ui` and `m29_soak` have their own
`main.cpp` with the one-shot `g_valuation_added`; there a new asset now
gets its row (shared `account.cpp`) but no price, and is counted in
`(N not in total)`. **Left as it is:** an asset Kraken has no
`<ASSET>/<fiat>` market for still takes one of the 16 market slots and
never gets a price; pairs are never removed, so an account that rotates
through many assets fills the market table until the next reset.

### Setup without the card (scoped 2026-12-31, built in m30 to m33)

**Decided with the user.** This section is the design; m30 to m33 are
built and have their own sections below, which also say where they differ.

The reason: the project is to become public, and people expect to set a
device up from a phone. A hand-edited file on a card is a poor first
contact. A web page beside `kraken.conf`, with a second settings file,
was proposed first and rejected by the user as bolted on.

| What | Where |
|---|---|
| Long input: WiFi password, Kraken key | phone, on a page the device serves during setup |
| Watchlist, alarms, chart interval, currency, time zone, night mode | touchscreen, new Settings tab |
| Backup and restore | microSD card, optional |

**One source of truth: NVS.** All settings, credentials and alarms live
in the internal flash. No file on the card overrides them.

- Stored as one versioned record with a checksum, written whole. A
  record that is missing, short or damaged is a failure and is reported;
  it is never replaced by defaults without a word (the sibling project
  lost a configuration that way).
- A configured device does not touch the card at boot and runs without
  one. The card is mounted only for a backup or a restore, and released
  after it. The rule against `readPins()` while it is mounted stands.
- The parser in `config_store` stays: restore reads the same
  `key = value` syntax, and the bring-up tests still read `/kraken.conf`.

**First start.** With no settings stored, the device opens its own WiFi
(WPA2, a new random password each time) and shows a QR code to join it.
The setup page opens as a captive portal; once a phone has joined, the
glass shows a second QR code with the address, for phones that do not
open it. The page takes WiFi and, optionally, the Kraken key. The device
then tests WiFi, clock, market feed and key, and reports **on the
glass**, because the phone may lose the setup WiFi when the radio
changes channel. A rejected key does not discard working WiFi settings.
Without a key the device shows prices and no portfolio. The first screen
says to copy the key beforehand: the phone may have no internet while it
is on the setup WiFi.

**Later changes.** `Settings > Phone setup` opens the same WiFi and page
again. The web server exists only while that screen is open and closes
after 10 minutes. There is no server on the home network, hence no web
password, and the key crosses only the WPA2 link of the setup WiFi. The
page never returns a stored secret; it can only replace one.

**Backup to the card** (asked for by the user).

- `Settings > SD card > Back up now` writes `/kraken-backup.conf` in the
  `kraken.conf` syntax, so it can be read and edited on a computer. It
  holds the watchlist, alarms, chart interval, currency, time zone and
  night mode.
- WiFi password and Kraken key are left out unless switched on for that
  backup. The switch is off each time the screen opens, and says that
  whoever holds the card can read them.
- Written to a temporary file, read back through the parser, then
  renamed. The previous backup is kept as `/kraken-backup.old`. Success
  is shown only after the read-back.
- `/kraken.conf` is still never written by the device.
- No automatic backup: it would mount the card unasked.

**Restore** reads `/kraken-backup.conf` or a hand-written `/kraken.conf`,
shows what it holds (secrets as `set` / `not in this file`), and changes
nothing until confirmed. It replaces the settings; credentials missing
from the file are kept as they are. A file with one bad line is refused
whole, as today. This is also the path for existing devices: the first
start offers `Load from SD card`. An `/alarms.conf` beside `kraken.conf`
is restored with it.

**Erase everything** (hold 3 s) erases the whole NVS partition, not just
the keys, since deleted NVS entries can remain readable in flash. The
nonce high-water mark is written back afterwards: it is no secret, and
losing it could lock out the same key ("The nonce trap"). The card is
not touched.

**Security.** Whoever holds the device can read the key from its flash,
as they can read it from the card today. The protection stays the
read-only key. Flash or NVS encryption stays out for the reason given in
"The security posture". Secrets are not printed on serial, the glass or
the page, and the backup is the only place they are written in clear,
on request.

**Consequences for the code.**

- "Only the network task touches a socket" needs an exception for the
  setup server. Its handlers queue; they do not write NVS or the card.
- A changed watchlist applies without a reset. Adding a pair while
  running exists (the alarms use it); removing one does not: market
  slots are never freed today.
- The feeds are stopped while the setup WiFi is open.
- `LV_USE_QRCODE` is off in `include/lv_conf.h`.

**Milestones**, each verified on hardware before the next:

1. **m30** - the risk first: setup WiFi, captive page and QR code beside
   the running panel, nothing stored.
2. **m31** - the NVS record, restore from the card, boot without a card.
3. **m32** - first start end to end, including the tests on the glass.
4. **m33** - Settings tab, live watchlist, backup, erase.

The user approved the screens on 2026-12-31. Open from the same review:
the Alarms tab is to be reworked, in the manner of the Watchlist screen;
sketched, approved, and built with m33.

After that, for the public release: flashing from the browser, so that
nobody needs PlatformIO.

**Screens:** sketched at 800x480 with the product's colours and fonts
before each was built; the sketches are not in this repository.

**Not known, to be settled in m30:** whether the picture stays steady
with the setup WiFi open; its cost in internal RAM; how iOS and Android
treat the captive page when the user switches apps to copy the key.
**Not looked up:** whether Kraken lets a key report its own permissions,
so that a key that can trade could be refused.

### Measured on hardware (m30, 2026-12-31)

`m30_setup_wifi`: access point, DNS and page (`app/setup_portal`) in one
task on core 0, QR screens (`app/setup_screen`) on core 1, the product's
six HybridCompile keys. Stores nothing. No new library: `WebServer`,
`DNSServer` and the access point come with the core. The feeds do not
run in this build.

| Stage | Internal free | Largest block | Low-water |
|---|---|---|---|
| display + LVGL | 274,132 | 221,172 | 274,132 |
| setup WiFi open, no phone | 212,392 | 172,020 | 211,680 |
| phone joined, WiFi test running | 210,708 | 167,924 | **205,172** |
| closed again | 249,820 | 167,924 | |

- An open session costs about 60 KB. After the first one 24 KB stay
  taken.
- **Panel counters clean** in both runs: VSYNC gap max 25.6 ms, no
  present timeout, no writeback failure, including the WiFi tests and
  the channel changes they bring. Drawing a new page takes one LVGL pass
  of up to 140 ms.
- **The whole path works on the user's phone:** joined by QR code, page
  loaded, a wrong password reported on the glass, the right one accepted
  with an address. The phone stayed on the setup WiFi through the failed
  test (user), and got the answer before the radio moved.

**Found by the user in the first run:** after a failed test the phone
could not get back to the form. The page after "Save" was a dead end,
and the one reload in the log ended in `connection reset by peer`. The
form now stays in the page: it is sent with `fetch`, the page asks
`/state` once a second, and a failure brings the form back with
everything still in it. The page also goes out in one piece instead of
about a hundred small chunks; whether the chunks caused the reset is not
known. Second run: the form came back by itself, then OK (user).

**Seen by the user:** the picture was steady throughout. The phone is an
Android one: after the QR join it posts a "sign in required"
notification, and the page opens on a tap on it, not by itself. The
glass now names that message.

The extra tap is left as it is. Whether to open the page or post a
notification is the phone's decision; nothing found on 2026-12-31 lets
an access point force it. Android 11+ also knows a captive portal API
(DHCP option 114), but that expects a JSON answer over HTTPS with a
certificate the phone trusts, which a device on its own WiFi cannot
offer, and it is not documented to skip the notification.

**Not verified:** that new text on the glass; an iPhone (the user has
none); switching apps to copy a key; opening and closing many times in one boot (one
close per boot was measured); the 10-minute timeout; two phones; a
hidden network; the feeds stopping and coming back around a session.

### Measured on hardware (m31, 2026-12-31)

Built into the product (`m28_alarms`), no environment of its own.
`drivers/settings_store` keeps `config_store::Values` as one NVS record
with version, size and CRC, reads it back after every write, and compares.
`app/restore` shows a card's `kraken.conf` and stores it on confirmation.
Alarms are saved into the same record; `alarms.conf` is only read, on a
restore. `boot::halt()` and the "reset to try again" screens are gone:
the restore screen says the same and can read the card again.

**Seen by the user:** the first start offered the card's settings and ran
on them after "Load"; a power cut with the card removed came up complete
(watchlist, portfolio, alarms); an alarm set without a card survived a
power cut; a changed file (PAXG/EUR added as first pair) loaded from the
status screen, with gold on the chart; the same without a card said so,
and "Cancel" kept the settings. Panel counters clean throughout (VSYNC
gap max 25.7 ms, no timeout), internal low-water 186 KB.

**On the host** (28 checks, address sanitizer, fake NVS): every single
altered byte of the record is detected, a short or empty record is
"damaged" and leaves the caller's data alone, a failed or corrupted write
is reported, credentials missing from a file are kept.

**The restart that is not a software reset.** The first build asked for
the restore through a flag in RTC memory and `esp_reset_reason() ==
ESP_RST_SW`. The user got a plain reboot: `ESP.restart()` had come back as
`ESP_RST_WDT` (7). In m32 it was 7 again out of the running product, but
`ESP_RST_SW` (3) both times out of the setup. Why is not known. The flag
alone decides now, and is cleared when the screen is left.

**A trap removed:** `nonce::begin()` erased the whole NVS partition when
it had no free page. That cost the nonce history before and would cost
the settings now; it reports a failure instead. The Arduino core does the
same erase at startup, before our code, and that cannot be reached; it
would show up as "no settings".

`Values` is stored as it lies in memory. A `static_assert` on its size
stops a build that changes it without a new record version.

**Not verified on hardware:** a damaged record, a write failure, power
lost during a save, a bad file on the new screen, a file without
credentials. `m27_ui` and `m29_soak` still take their settings from the
card and only compile; alarms added there are not saved.

### Measured on hardware (m32, 2026-12-31)

The first start, end to end, in the product. `setup_portal` hands what
was entered to `setup_check`, in the portal's task: SNTP, one public
`Ticker` call, then `Balance` and `GetWebSocketsToken`, the two calls that
need the two permissions. What is stored:

- key accepted, or not testable (no internet, Kraken busy): as entered;
- key rejected: the WiFi, and the key the device had before, if any.

Finished or cancelled, the setup ends in a restart, so the product never
starts on a heap and a radio the setup has used. "Phone setup" on the
status screen opens it on a configured device; stored passwords and keys
are not sent to the page, it only says that there are some.

Tested with `m32_first_start`: the product with a second NVS record that
starts empty, so the real settings stay. That record stays in the flash
afterwards, with what was entered, until "Erase everything" clears it.

**Seen by the user** (Android, a temporary key): a private key with one
character changed was rejected on glass and phone, and corrected without
joining again; then four times OK, Start, prices and portfolio; "Phone
setup" and "Cancel" kept the settings. A held asset outside the watchlist
(for its valuation) shows up in Market as well, as before. Setup low-water
175 KB internal, VSYNC gap max 25.6 ms, no timeout.

**In a browser** (the page against a stub server): the key form comes back
with its entries after a rejection, a stored WiFi is preselected and its
password may stay empty, skipping keeps the stored key.

**Fixed on the way:** `getWebSocketsToken()` left `lastError()` pointing
into its dead stack frame when Kraken refused.

**Not verified on hardware:** a key with one permission missing, no
internet behind the WiFi, changing WiFi or key on a configured device,
first start without a key, the card from the first-start screen, an
iPhone.

### Measured on hardware (m33, 2026-12-31)

Settings tab, live watchlist, backup, erase, reworked Alarms tab, after
sketches the user approved. Every change goes through `settings::change()`:
stored and read back first, used after that; a failed write changes nothing
and says so.

- **Record version 2:** new field `alarm_wake`. A version 1 record is
  converted in memory (`alarm_wake` = on) and written as 2 at the next
  change. Going back to an older build then reports a damaged record.
- **Live watchlist:** `market::setSymbols()` takes the whole wanted list
  (watchlist, alarms, the pair in the alarm page, valuation), keeps known
  prices, and subscribes and unsubscribes the difference.
- **Pair search:** `AssetPairs`, 671 KB and 1441 pairs on 2026-12-31, 1341 of
  them online, fetched on the net task when a search opens. Requested as
  HTTP/1.0, which comes without chunked encoding, and parsed as it streams.
- **Alarm outputs:** "Display only" is the default for new alarms; existing
  alarms and `alarm` lines without an output keep theirs.
- **Night mode:** a fired alarm lights the display until confirmed, unless
  switched off (asked for by the user). A touch in the dark now only wakes;
  before, it also pressed what was under it.
- **Phone setup, restore and erase run after a restart**, before the feeds.
  Erase is asked for by two words in RTC memory, one the inverse of the
  other, because noise after a power cut must not start it.
- The buttons left the hidden status screen. The armed count in the status
  line counts ARMED only (confirmed ones were included).
- **Prices below 0.01** had no readable chart axis; fixed. In Market,
  bid/ask stay empty when two such prices do not fit the column.

**On the PC** (the real LVGL and the product's UI sources, fake NVS, card
and socket, address sanitizer): 96 checks, simulated taps through every
page, pictures compared by eye with the sketches; the 28 of m31 again.
Covered: conversion of a version 1 record, a failed write, backup with and
without credentials read back equal, an unwritable password refused, no
card, both files on the restore screen, erase with the nonce mark kept.
The pair parser ran on the real reply saved from Kraken.

**On the board:** starts from the version 1 record with watchlist and
alarms intact, both sockets up, no present timeout in the first 170 s,
longest LVGL pass 67 ms once running, internal low-water 182 KB.

Reports were missing from the serial log now and then (the one at 160 s,
between those at 150 and 170 s). The loop ran it: its counters had been
reset. Output is dropped when the port does not take it, by design; why it
did not take it is not known.

**Seen by the user**, all five points of the test list: a pair added by
search, moved up and deleted, with Market following at once; an alarm that
fired, its banner, and OK; night mode going dark, a touch that only wakes,
and an alarm lighting the display until confirmed; a backup with
credentials; then "Erase everything", the first start, and everything back
from that backup.

**Not verified on hardware:** the alarm wake switched off; a backup without
credentials; a backup without a card or onto a full one; a failed write or
erase; power lost during an erase; a new alarm on Output 1 or 2; the chart
of a very cheap pair; a full watchlist of 8 with a full market table.

### Flashing from the browser (m34, 2026-12-31)

A static page with one Install button: `web/index.html`, put together by
`web/build_site.py` from a finished build. ESP Web Tools 10.5.2 does the
writing; the package is fetched at build time, checked against its
SHA-512, and served from our own page.

- **Four parts, not the factory image.** The factory image has 0xFF at
  0x9000 to 0xDFFF, so writing it erases the settings. Bootloader, partition
  table, OTA data and firmware go out separately and leave NVS alone. The
  script cuts them from the factory image and stops if that image holds
  data in the NVS region. "Erase device" in the dialog is off by default
  and erases the whole chip.
- **The chip is recognised, the board is not**; the page says so under the
  button.
- **GitHub publishes, Forgejo does not.** GitHub is a public mirror. Its
  workflow turns a tag `v*` into a release and the page, from one build.
  Forgejo only builds. The firmware lies on the page itself, because a page
  may not fetch GitHub release files. The page is deployed without a
  `gh-pages` branch, which a mirror push could delete.
- The picture on the page is the product's own UI drawn by LVGL on a PC,
  with real BTC/EUR closes.

German prompts in `m29_soak` and quotes in this file were translated on the
same day; the quotes above are translations.

**Seen by the user**, page served from localhost: an update with "Erase
device" off kept WiFi, watchlist and alarms; an install with it on led to
the first start, and the settings came back from the card's backup.

**v1.1.0-rc1:** the mirror and the workflow work, build and release came out
complete, the page was skipped as intended. The update file from that
release was flashed to the board: settings kept, both sockets up, no present
timeout, and the user found clock, prices, touch, watchlist and alarms fine.

- **A tag alone does not start the mirror.** Forgejo syncs on commits to a
  branch, otherwise at its interval. Push the tag together with a commit, or
  press "Synchronize now".
- **An open flash page holds the port.** Firefox still had it after the
  install, and esptool could not open it until the tab was closed.

**Not verified when this was written:** the page over https; Windows and
macOS; a board that never ran this firmware.

**The public history starts with one commit** (decided with the user). The
earlier one is kept in a private archive, so commit hashes in this file from
before 2026-12-31 cannot be looked up in the public repository.

### Open

- ~~Which fiat the portfolio is valued in, and whether valuation uses
  Kraken's own quote pairs or a single conversion.~~ m27: the card's
  `fiat`, priced from `<ASSET>/<fiat>` tickers, fiat 1:1, unpriceable
  assets shown as `—` and excluded from the total. Cross-rates later.
- ~~Whether the watchlist is fixed from the config file or editable on
  the touchscreen.~~ m27: card-only. On-glass editing is a later stage.
  Built 2026-12-31 as m33, see "Measured on hardware (m33)".
- ~~The WebSocket library choice (m25) and the JSON library choice.~~
  Settled in m25: `links2004/WebSockets@2.7.3` and cJSON, on measurement.

---

## Open questions

- Nothing blocking. Phase 2 is scoped above; the open items are listed
  under it and are all decidable at their milestone.
- Standing constraints any feature has to live with: no spare GPIOs, no
  battery telemetry, backlight is on/off only, UART0 is the RS485 port,
  and internal RAM — not PSRAM — is the scarce resource once WiFi and
  TLS are running.

> **Later state (note added 2026-12-28, read from the code).** With mbedTLS allocating
from PSRAM in the product environments, the internal-RAM low-water of
the unattended runs was about 168 KB. Internal RAM is still what WiFi
and the task stacks draw on, and the environments on the prebuilt core
(`m21`–`m26`) still have mbedTLS in internal RAM.
