# waveshare_touch43b — Claude Instructions

## What this is

Firmware for the Waveshare **ESP32-S3-Touch-LCD-4.3B** — a 4.3" IPS
capacitive-touch dev board (ESP32-S3-WROOM-1-N16R8, 16MB flash, 8MB
PSRAM, 800×480 RGB parallel panel, CH422G IO expander, CAN + RS485,
microSD, USB-C, Li-battery charge/boost).

**The product is a read-only Kraken portfolio and market display**
(scoped with the user 2026-09-06): a watchlist with live prices, the
account's balances valued in one fiat, a chart, and price alarms on the
two isolated outputs DO0/DO1. No trading, ever — that would change the
threat model and has to be re-scoped, not bolted on (SPEC, "The security
posture is the read-only key").

The project reuses the *working method* of its sibling
`../rlcd42` (the ESP32-S3-RLCD-4.2 firmware) but not its
hardware or product. That board is a reflective mono SPI LCD with audio;
this one is a parallel-RGB colour touch panel with industrial buses.
**None of the rlcd42 driver work carries over.** What carries over is
the phased method, the source-trust discipline, the code style, and the
doc discipline. All of that is below.

**`SPEC.md` is the source of truth — read it at the start of every
session.** It is both the hardware map and a dated lab record:
measurements, decisions, failed hypotheses. Later sections supersede
earlier ones; where that happened the earlier text carries a note
pointing forward. `README.md` is for visitors; build, behaviour and
architecture are in `docs/DEVELOPMENT.md`, settings in
`docs/CONFIGURATION.md`.

---

## Where the project stands

- **Phase 0 (hardware discovery): done.** Schematic-verified map in
  SPEC.
- **Phase 1 (driver bring-up, m10–m19, plus LVGL in m20): done.** Three
  items stay blocked on hardware, not code: the RS485 `RO` voltage needs
  a meter, a real RS485 bus test needs a peer, CAN above 250 kbit/s
  needs the termination switch.
- **Phase 2 (the product, m21–m29): done as scoped**, including what
  came after m29: mbedTLS in PSRAM, the chart, tap-to-chart, time zone,
  token backoff, night mode, Focus and Alarms tabs, alarms set on the
  glass, boot screen, hidden status screen, RTC seed before the network.
  Two unattended runs (19.5 h, 21.7 h) and the coin-cell power-cut test
  are recorded in SPEC.
- **The product build is the `m28_alarms` environment.** There is no
  separate "product" env; `default_envs` is still `m10_skeleton`.
- What SPEC lists as not verified is still not verified — read the "Not
  verified" blocks before claiming anything works.

---

## The method we carry over from the sibling project

### Phases

- **Phase 0 — hardware discovery.** A complete, source-verified
  inventory of every subsystem, distilled into `SPEC.md`, with the
  primary sources backed up under `docs/`. No code.
- **Phase 1 — driver bring-up.** One driver module per peripheral in
  `src/drivers/`, each with its own minimal test firmware
  (`src/tests/mXX_*/main.cpp`) selected by a per-milestone PlatformIO
  env, verified on hardware by serial output before moving on. Mirrors
  the vendor's numbered-example structure. No application logic.
- **Phase 2 — the product.** Product code lives in `src/app/`, kept out
  of `drivers/` because it knows about Kraken and screens. Still one env
  and one `main.cpp` per milestone.

### Source-trust ranking (the rule that made the sibling project work)

Schematic and register-level driver source **outrank** prose docs and
even the schematic's own summary tables. A GPIO-allocation table can
list a chip with no real footprint; a vendor README can list wrong
pins. **Verify against a real component symbol on the schematic, never
a table entry or a product-page sentence.** When two sources conflict,
probe the live hardware rather than pick one.

Two additions this project paid for (SPEC, "The schematic is current,
and it does show the coin cell"): absence of a part in an extraction is
not evidence of its absence in the design; and what the user reports is
physically on the board in front of them outranks any reading of a
document.

### How we work

- **Verify on hardware before calling something done**, and say plainly
  what was *not* verified. "Builds" is not "works".
- **A display's health is not in its own log.** A whole day went to
  stalls that the counters did not show. Ask the person at the glass
  whether the clock ticks; a touch test without a person is not a test.
- **Anything worth seeing on serial is reprinted**, never printed once
  at boot — the reader attaches late, and a reset kills its descriptor.
- **Update `SPEC.md` and the affected `docs/` file in the same commit**
  as the behaviour change. Settled decisions go into SPEC immediately —
  what changed and why. `README.md`, `docs/DEVELOPMENT.md`,
  `docs/CONFIGURATION.md` and this file follow when the
  user-visible behaviour, the envs or the module layout change.
- **Commit messages carry the reasoning**: what changed, why, what was
  verified, what was left unverified. Repos are created **private**.
- **Complexity posture**: harden over feature-chase. Failure paths must
  be explicit — no partial work reported as success.

---

## Code style (carried over verbatim — board-independent)

- C++, PlatformIO, `framework = arduino`, `platform = espressif32`
  **pioarduino fork**. The stock/Tasmota espressif32 platform strips
  mbedTLS (no TLS, `esp_mqtt` unlinkable). The sibling project hit this
  and switched; this project started on pioarduino.
- **No Arduino `String`** — `const char*` or fixed char arrays. Confine
  it to library API boundaries where unavoidable.
- **Comments explain why, never what** — constraints, workarounds,
  invariants, measurements.
- **Large buffers in PSRAM** (`MALLOC_CAP_SPIRAM`). The framebuffers
  (768 KB each, two in the product), LVGL's 512 KB heap, the candle
  arrays and — in the product envs — mbedTLS's buffers all live there.
- Native USB-CDC on boot for logging (`ARDUINO_USB_MODE=1`,
  `ARDUINO_USB_CDC_ON_BOOT=1`). The pioarduino core auto-resets on
  DTR/RTS — host tooling must open the port with DTR/RTS pre-deasserted,
  and on Linux clear HUPCL first (SPEC, "Attaching a serial monitor
  resets the board").
- Board base `esp32-s3-devkitc-1`, `memory_type = qio_opi` (N16R8 =
  quad flash + octal PSRAM), `flash_size = 16MB`.

Rules the product added, each visible in the code today:

- **A secret is never printed** — not truncated, not as a length.
  `config_store::report()` shows `set` / `missing`.
- **Balances never go to serial.** The glass shows them; the log does
  not.
- **Serial never blocks**: `Serial.setTxTimeoutMs(0)` in `setup()`. The
  product must not depend on a serial reader.
- **Only the network task touches a socket** (exception: the setup
  portal's task, which never runs beside it). The UI queues, the net
  task sends. Shared tables are read and written under
  `net_task::Lock`; copy under the lock, format outside it.
- **The device never writes `kraken.conf`** (its backup is
  `kraken-backup.conf`, written only on request). Settings and alarms live in
  one NVS record (`settings_store`); it is read back after every write,
  and a damaged one is reported, never replaced by defaults.
- **Never erase the NVS partition as error handling**: it holds the
  settings and the nonce mark.
- **No `readPins()` while the card is mounted or as a background poll**
  — it floats SD_CS and flashes the backlight.

---

## Hardware facts that shape the code (verified — details in SPEC)

- **The CH422G fronts six lines** and nothing else: touch reset (EXIO1),
  DISP + backlight (EXIO2, one bit for both, on/off only), panel reset
  (EXIO3), SD chip select (EXIO4), isolated inputs DI0/DI1 (EXIO0/5).
  The isolated outputs DO0/DO1 are its OC0/OC1. It has no device
  address (the address byte is the command), its output-enable is
  **global**, and it keeps its state across an MCU reset.
- **Reading the isolated inputs tri-states all eight IO pins for
  ~1.5 ms**: harmless to touch and panel, a backlight flash, and fatal
  to a card transfer (the card then needs a remount).
- **The RGB panel is bandwidth-critical.** Bounce buffers of 10 lines;
  the usable window is 5–10. A starved panel is invisible to software —
  the refresh rate does not change.
- **One I2C bus, mutex-guarded**: CH422G, GT911 (`0x5D`), PCF85063A
  (`0x51`), and the external header.
- **RS485 has no direction line at all** — hardware auto-direction from
  TX. Open a plain UART; never the half-duplex RS485 mode. GPIO43/44
  are UART0's pads, so logging stays on USB-CDC.
- **No spare GPIOs, no battery telemetry, no card-detect signal.**
- **The RTC has a coin-cell holder (`BAT1`, CR927)**, separate from the
  LiPo connector `J5`. With a cell fitted the RTC keeps time across a
  power cut (proven 2026-09-09). The firmware must still work without
  one: the RTC is believed only when its oscillator-stopped flag is
  clear and its date is plausible, and **the nonce never comes from the
  RTC**.

---

## Directory conventions

```
README.md                for visitors: what it is, install, key, backup
SPEC.md                  source of truth (hardware map + dated lab record)
CLAUDE.md                this file
docs/                    links to the primary sources (see docs/README.md)
  DEVELOPMENT.md         behaviour in detail, build, environments, architecture
  CONFIGURATION.md       all settings and the card's file
  images/                the screens shown in README.md, drawn on a PC
  kraken.conf.example    template for the card's configuration file
src/
  board_pins.h           single pin-map header
  drivers/               one module per peripheral or service
  app/                   product code (Kraken feeds, alarms, UI)
  tests/mXX_*/           per-milestone test firmware; m28_alarms is the product
include/
  lv_conf.h              LVGL configuration
partitions/              project-local copy of the core's default_16MB.csv
web/                     flash page and its build script
platformio.ini           one env per milestone
build_info.py            pre-script: git revision into include/build_info.h
lvgl_demos.py            pre-script for m20_lvgl_bench only
```

Credentials exist in the device's NVS and in `/kraken.conf` on the card,
which the bring-up tests still read. A filled-in copy never belongs in the repository.
Generated and gitignored: `sdkconfig*`, `include/build_info.h`, `.pio/`.
So are `managed_components/` and `.dummy/`, and `platformio.local.ini`
(this machine's `upload_port`).

Datasheets, schematic and vendor code are in the private repository
`kraken-display-docs`, expected at `../kraken-display-docs`. Never commit
such files here: most may not be redistributed (GT911 is marked
confidential), and the history was rewritten once to remove them. A new
or updated library in the firmware goes into `THIRD-PARTY-LICENSES.txt`.

## Settled — do not relitigate unless asked

Toolchain and language (pioarduino platform, C++, PlatformIO) · the
phased method · schematic + register-level source as hardware truth,
never product-page prose · the document repository as primary-source backup.

Amended 2026-09-06 (see SPEC, m27 "The toolchain change"): the product
envs use pioarduino's **HybridCompile** — `framework = arduino` plus
`custom_sdkconfig` — so the Arduino core's IDF libraries are rebuilt
from source with keys the prebuilt core cannot reach. The framework is
still Arduino; the code did not change. Do not use `framework = arduino,
espidf` — that is a different, heavier route.

The six keys, as they stand in `platformio.ini` (`[env:m27_ui]`): XIP
from PSRAM (`SPIRAM_FETCH_INSTRUCTIONS`, `SPIRAM_RODATA`),
`LCD_RGB_RESTART_IN_VSYNC=n`, `LCD_RGB_ISR_IRAM_SAFE=y`, and mbedTLS
allocating from PSRAM (`MBEDTLS_INTERNAL_MEM_ALLOC=n`,
`MBEDTLS_DEFAULT_MEM_ALLOC=y`; not `EXTERNAL_MEM_ALLOC`, which
boot-loops on core 4). `RESTART_IN_VSYNC` went off, on and off
again; the final `n` is the vendor's setting and the reasoning is in
SPEC ("Closed (23:09)"). Do not flip it without reading that.

Settled in Phase 2, with the reasoning in SPEC:

- Read-only API key; credentials in NVS (since m31), never in the
  repository or the image. The card is optional, for loading settings.
- Setup without the card: phone for long input, glass for the rest, one
  source of truth in NVS (SPEC, "Setup without the card"; m30 to m33).
- Settings change through `settings::change()` only: stored first, then used.
- WebSocket library `links2004/WebSockets@2.7.3`, JSON with the core's
  cJSON — both chosen on measurement (m25).
- Network on core 0 in its own task, UI on core 1.
- LVGL in direct mode on two framebuffers; tables as label grids.
- `LV_DRAW_SW_DRAW_UNIT_CNT` stays 1 — two was measured, no gain.
- Alarms are local signals with a latch and an acknowledge; they never
  touch the account.

## Environments

- `m10`–`m26` (and `m20_lvgl_bench`, `m21_wifi_tls_noui`) build against
  the stock prebuilt core libraries.
- `m27_ui`, `m27_ui_nonet`, `m28_alarms`, `m28_alarms_selftest`,
  `m29_soak`, `m30_setup_wifi` and `m32_first_start` carry `custom_sdkconfig` (all but the first by `extends`).
  Building an env without it restores the stock libraries, and building
  a hybrid env again rebuilds them — minutes each way. Batch work by
  env.
- `upload_port` is pinned to the board's `/dev/serial/by-id` path in
  `platformio.local.ini`. Check that it is set before flashing: without it
  PlatformIO may pick another ESP32 on this machine.
- CI: Forgejo (`.forgejo/workflows/firmware.yml`) builds `m28_alarms` on every
  push and publishes nothing. The GitHub mirror (`.github/workflows/release.yml`)
  turns a tag `v*` into a release and the flash page (`web/`). Tag only what
  ran on hardware. A changed `core_dir` has to be changed in the Forgejo file
  too (`CORE_DIR`). Never change anything on GitHub directly.
  Push a tag together with a commit (`git push --atomic origin master <tag>`):
  a tag alone does not start the mirror.

## Open

Not yet done or not verified, per SPEC: the
RS485 `RO` level and a real bus test; CAN above 250 kbit/s with
termination; the bad-key case; a DST
transition; a run of days; card removal while running; a boot with the
AP absent or without internet (the boot retry was tested with the client
blocked at the controller); a Portfolio of more than 7
assets; an asset bought while running; an iPhone on the setup WiFi.
Deferred by decision: Kraken cross-rates for valuation.
