# waveshare_touch43b

Firmware for the Waveshare **ESP32-S3-Touch-LCD-4.3B**. The product is a
**read-only Kraken portfolio and market display**: a watchlist with live
prices, the account's balances valued in one fiat currency, a price
chart, and price alarms that switch the board's two isolated outputs.
It never trades and cannot: the API key it is given is read-only by
decision (`SPEC.md`, "The security posture is the read-only key").

This file is the entry point. **`SPEC.md` is the source of truth and the
lab record** — hardware map, every measurement, every decision and the
reasoning behind it. `CLAUDE.md` holds the working rules. `docs/` holds
the primary sources (schematic, datasheets, vendor code) and the
configuration template.

Everything below describes what the code in this tree does. Where
something was verified on hardware, `SPEC.md` records it; this file does
not repeat those records and does not add claims of its own.

---

## Hardware

| | |
|---|---|
| Module | ESP32-S3-WROOM-1-N16R8 — 16 MB quad flash, 8 MB octal PSRAM |
| Display | 4.3" IPS, 800×480, ST7262, 16-bit parallel RGB (no control channel) |
| Touch | GT911 capacitive, I2C `0x5D`, INT on GPIO4 |
| IO expander | CH422G on I2C — touch reset, panel reset, DISP/backlight, SD chip select, two isolated inputs, two isolated open-drain outputs |
| RTC | PCF85063A, I2C `0x51`, backed by a CR927 coin cell in the holder `BAT1` when one is fitted |
| Storage | microSD over SPI (1-bit), chip select on the expander |
| Buses | CAN (TJA1051T/3, GPIO15/16), RS485 (SP3485EN, GPIO44/43, hardware auto-direction) |
| USB | native USB-Serial-JTAG on GPIO19/20 — flashing and logging; there is no UART bridge |

The backlight is on/off only (one expander bit shared with the panel's
DISP pin). Every module GPIO is allocated. The full pin map is in
`SPEC.md` ("Full GPIO map") and, as code, in `src/board_pins.h`.

The product uses display, touch, expander, RTC, microSD, WiFi and the
two isolated outputs **DO0/DO1**. The CAN and RS485 drivers and the
isolated inputs are brought up and tested (Phase 1) but not used by the
product.

---

## What the device does

### Boot

On the product build (`m28_alarms`) the order is: I2C, expander, RTC →
load the settings from the internal flash → display (two framebuffers),
touch, LVGL, the UI (built but not shown) → **boot
screen** → clock seeded from the RTC if the RTC can be believed → WiFi →
SNTP → nonce store → the network task (chart history, market socket,
account socket).

The boot screen shows a self-drawing line, the build revision, one dot
per stage (settings, display, wifi, time, history, market, account: grey
pending, blue running, green done, red failed with the reason, muted
skipped) and a progress bar. It cross-fades to the UI when both sockets
are up (or the market socket alone when no API credentials are
configured), or at a deadline: 30 s after it appeared, 4 s after a
failed stage.

Failure behaviour, as coded:

- **No settings stored, or a stored record that is damaged:** the display
  opens its setup WiFi and shows the first-start screens (see
  Configuration); **Load from SD card** is offered there too. Meanwhile
  there is no UI and there are no alarms (DO0/DO1 released), and serial
  repeats `[state] SETUP - ...` (or `RESTORE`) every 10 s.
- **A card that cannot be loaded** (no card, no file, a bad line): the
  screen says which, with the parser's `line N: ...`, and nothing is
  stored. **Read card again** tries again, no reset needed.
- WiFi not associating within 20 s, or SNTP not answering within 15 s:
  the stage turns red, the UI is shown without data 4 s later, **and the
  device keeps trying by itself** (since 2026-12-28; the WiFi case is
  verified on hardware, the SNTP case only on the host — `SPEC.md`,
  "Boot retry and the Portfolio total"). Once a second the loop checks for a lease and then for the
  time; it restarts the connect, or the SNTP client, after 15 s, then
  30 s, 60 s and every 2 min. Meanwhile the status line says so: `wifi
  DOWN (retrying, next restart in 42 s)`, then `wifi ok (no time yet,
  SNTP restart in 12 s)`. When both are there the rest of the boot runs
  once: nonce store, network task, history, sockets. (A WiFi or socket
  loss *after* a successful boot is a different path and recovers by
  itself — `SPEC.md`, m29.)
- The nonce store (NVS) failing, or the network task not starting: the
  stage turns red, nothing is fetched, and the status line says
  `(stopped: ..., needs a reset)`. Not retried: both are local faults
  that a network coming back does not change.
- No `api_key`/`api_secret`: market data only; the Portfolio tab stays
  at "waiting for account data...".

### Screens

A tab bar across the top; tap a tab or swipe sideways. A status line at
the bottom shows the local clock with its zone abbreviation, `wifi
ok|DOWN` (followed, while the boot-time network bring-up is not through,
by what it is doing in brackets), `market` and `account` as `live`
(heartbeat younger than 5 s), `stale` or `down`, the last account error
if any, and `alarms N armed`.

| Tab | Shows |
|---|---|
| **Market** | One row per tracked pair: last, bid / ask, 24 h change. Up to 8 rows. The charted pair is in the accent colour. **Tap a row** to chart that pair; the display jumps to the Chart tab. |
| **Portfolio** | One row per held asset: amount and value in the configured fiat, and a total. Each asset is priced from its `<ASSET>/<fiat>` ticker; the fiat itself counts 1:1; an asset with no usable price shows `-` and is left out of the total. Up to 7 rows, the total below them; it covers **all** held assets, shown or not, and says what it leaves out: `Total  1234.56 EUR   +3 more   (2 not in total)` — three assets have no row, two assets (anywhere in the account) are not in the sum. |
| **Chart** | Line chart of closing prices for the selected pair: up to 720 candles at `chart_interval` minutes, five price labels, three time labels in the display time zone. The title shows the last close, the change over the span and the candle count. Redrawn when the data changed, at most every 10 s. After a tap on another pair the old curve goes at once and `Loading <pair> ...` stands in its place; if the load fails, the text says so and another tap on the pair in Market tries again. |
| **Focus** | The selected pair large: price, 24 h change in green or red, bid/ask, and a sparkline of the last 24 hours. |
| **Alarms** | One row per alarm: pair, level, the price now and how far it has to go, output, state, and a button: **X** deletes, **OK** confirms a fired one. Tap a row to change it. **+ Add alarm** asks for the pair, then for the level. **History** lists the newest events since the last start. |
| **Settings** | Watchlist, Phone setup, Chart interval, Currency, Time zone, Night mode, SD card, Erase everything. See Configuration. |

"The selected pair" is one selection shared by Chart and Focus. At boot it is the first `watch` pair; a tap on a Market row
changes it.

Besides the watchlist, the market table also receives the pairs needed
to value the portfolio and the pairs named by alarms, so those appear as
Market rows too. The table holds 16 pairs; the tab shows the first 8. A
valuation pair that no longer fits leaves its asset without a price, and
the account table itself holds 16 assets; both cases are counted in the
total's `(N not in total)`.

An asset acquired while the device runs gets its Portfolio row, its
price pair and its place in the total without a reset, and so does one
that first appears after a reconnect (since 2026-12-28; host-tested,
**not yet seen with a real purchase** — `SPEC.md`, "Assets acquired
while running"). An asset sold completely keeps its row, at 0.

### Alarms

An alarm is a pair, a direction, a level and what it switches: nothing
(**Display only**, the default for new alarms), Output 1 (DO0) or Output 2
(DO1).

```
ARMED  --condition true-->  FIRED   output asserted, latched
FIRED  --acknowledge-->     ACKED   output released
ACKED  --condition false--> ARMED
```

`above` fires when the last trade price is greater than the level,
`below` when it is less. Alarms are evaluated once a second. Each output
is the OR of all fired alarms assigned to it. While any alarm is fired a
red banner replaces the status line, naming the fired alarms and
carrying the clock; **a tap on the banner confirms all of them**, **OK** in
the Alarms tab confirms one.

Alarms are stored with the other settings in the internal flash, at most 8. `alarm` lines in
`kraken.conf` are taken over when that file is loaded. Alarm state and the
event history are held in RAM only: after a reset every alarm starts
ARMED, outputs released, and an alarm whose condition is already true
fires again.

The alarms are local signals. They compare a public price with a
threshold; they do not touch the account.

### Night mode

Optional, under Settings. Inside the window the backlight is switched off;
a touch switches it back on for 30 s and does nothing else. A fired alarm
lights the display until it is confirmed; that can be switched off. There
is no dimming on this board.

### Hidden status screen

Hold a finger about 5 s on a tab button: a full-screen page of counters
opens (build revision, uptime, heap, time source, panel and LVGL
counters, touch, WiFi, both sockets, history, alarms and output states,
nonce writes, lock timings). A tap anywhere closes it. It shows no
secrets and no balances.

### Serial log

USB-CDC at 115200. The product prints bring-up lines, heap figures, a
status report every 10 s, and a line for any LVGL pass over 80 ms.
**Balances and secrets are never printed.** Serial output is
non-blocking; with no reader attached it is dropped.

Attaching a serial monitor can reset the board (DTR/RTS on the
USB-Serial-JTAG). `platformio.ini` sets `monitor_dtr = 0` and
`monitor_rts = 0`; for a raw attach on Linux see `SPEC.md`, "Attaching a
serial monitor resets the board — clear HUPCL".

---

## Configuration

The settings live in the **internal flash**: WiFi, Kraken key, watchlist,
alarms, chart, time zone, night mode. The device runs without a card.

### Setting it up with a phone

A device without settings opens a WiFi of its own and shows a QR code for
it. Scan it, tap the phone's "Sign in" message, choose the home WiFi, and
paste the Kraken key and private key (or skip them: prices only). The
display then tests WiFi, clock, prices and the key, each with its result
on the glass, and stores the settings. A rejected key is not stored, the
WiFi is; the key can be entered again or left out. The watchlist starts
with BTC, ETH and SOL in EUR; change it under Settings.

The setup WiFi has a new random password each time and closes after 10
minutes. The page itself is plain HTTP inside that WiFi.

### Changing them on the display

The **Settings** tab. A change is stored first and then used at once, no
restart. If it cannot be stored, the display says so and nothing changes.

- **Watchlist:** up to 8 pairs, with a search over the pairs Kraken trades.
  The first one is charted after a start. The last pair cannot be removed.
- **Phone setup:** opens the setup WiFi again, for another network or key.
- **SD card:** backup and restore, see below.
- **Erase everything** (hold 3 s): removes WiFi, key, watchlist and alarms
  and starts the setup again. The card is not changed.

Phone setup, restore and erase restart the display; there are no prices and
no alarms until they are done.

### Backup to a card

**Settings > SD card > Back up now** writes `/kraken-backup.conf` in the
format below, reads it back, and keeps the previous one as
`/kraken-backup.old`. WiFi password and Kraken key are left out unless
switched on for that backup: whoever has the card can read them.

### Loading them from a card

Either a backup, or a file of your own: a FAT-formatted microSD card with **`/kraken.conf`** in its root. Copy
`docs/kraken.conf.example`, rename it and fill it in. A device without
settings offers it on the first-start screen; later it is **Settings > SD
card > Read card**. With both files on the card the display asks which. A
changed card alone changes nothing. Loading replaces all
settings and alarms, except that a file without WiFi or without a Kraken
key keeps the ones the device has. `/kraken.conf` is only ever read.

`key = value` lines; blank lines and lines starting with `#` are
ignored. An unknown key, a line without `=`, or a value that is too long
rejects the whole file — nothing is applied in part.

| Key | Meaning | Default / limits |
|---|---|---|
| `wifi_ssid`, `wifi_pass` | WiFi network | up to 32 / 63 characters |
| `api_key`, `api_secret` | Kraken API key, **read-only permissions only** | optional; both or the portfolio stays empty |
| `fiat` | valuation currency | `EUR`; up to 7 characters |
| `chart_interval` | candle length in minutes | `60`; one of 1, 5, 15, 30, 60, 240, 1440 |
| `timezone` | display time zone: a known name or a POSIX TZ rule | `Europe/Berlin` |
| `night_from`, `night_to` | local hours 0–23 between which the display is off | unset; both are needed |
| `alarm_wake` | `on` or `off`: a fired alarm lights the dark display | `on` |
| `watch` | a pair in Kraken WebSocket v2 naming, e.g. `BTC/EUR` | repeatable, up to 8 |
| `alarm` | `<pair> <above\|below> <level> [do0\|do1\|none]` | repeatable, up to 8; without an output it is `do0`; any other word, or text after it, is refused |

Known time-zone names are listed in `docs/kraken.conf.example`; the
table itself is `time_sync::zoneRule()` in `src/drivers/time_sync.cpp`.
Only display uses the zone; the RTC, the nonce and candle times are UTC.

**`/alarms.conf`**, written by versions up to v1.0.1 for alarms set on the
glass, is loaded together with `kraken.conf` if it is there. Delete it if
you do not want those alarms back.

The file is plain text, and the internal flash is not encrypted. Whoever
holds the card or the device can get at the WiFi password and the API key
— which is why the key must be one that cannot move money. See `SPEC.md`,
"The security posture is the read-only key".

---

## Flash a release

**From the browser:** the flash page (its address is in the About box of
the GitHub repository) installs and updates over USB, with Chrome, Edge or
Firefox on a computer. An update keeps the settings unless "Erase device"
is switched on.

**By hand:** the [releases](../../releases) hold finished builds of
`m28_alarms`. They need no PlatformIO, only
[esptool](https://docs.espressif.com/projects/esptool/) 5
(`pip install esptool`) and a USB cable. For this board only.

New board, or one that ran something else. This overwrites the whole
program area including the settings stored on the chip:

```sh
esptool --chip esp32s3 write-flash 0x0 kraken-display-<version>-factory.bin
```

Board that already runs this firmware. Settings on the chip stay:

```sh
esptool --chip esp32s3 write-flash 0x10000 kraken-display-<version>-update.bin
```

If the release notes mention a changed partition table or a new Arduino
core, use the factory file. The display then starts, with the setup if it
has no settings ("Configuration" above). `SHA256SUMS` lists the
checksums.

---

## Build and flash

**PlatformIO Core 6.2 or newer** (6.1 refuses the platform) with the
**pioarduino** platform, pinned to release 61.04.00 = Arduino core
4.0.0 on ESP-IDF 6.1.1 (`framework = arduino`),
LVGL 9.6.1 and `links2004/WebSockets` 2.7.3 as library dependencies.

```sh
pio run -e m28_alarms -t upload      # the product
pio device monitor -e m28_alarms
```

There is **one environment per milestone**, each building `src/drivers/`
plus one `main.cpp` under `src/tests/`. `default_envs` is
`m10_skeleton`, so a bare `pio run` builds the skeleton test, not the
product — always name the environment.

`core_dir` in `platformio.ini` keeps this project's packages in
`~/.platformio-touch43b-core4` instead of the shared `~/.platformio`, so
other ESP32 projects do not replace its framework and compiler. The first
build on a new machine downloads about 5 GB there. To use the shared
directory, remove the line.

With one ESP32 board connected, PlatformIO finds the port itself. With
several, name the board in `platformio.local.ini` (gitignored), or pass
`--upload-port`:

```ini
[env]
upload_port = /dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_<serial>-if00
monitor_port = ${env.upload_port}
```

| Environment | What it is |
|---|---|
| `m10_skeleton` | boot, USB-CDC log, PSRAM check |
| `m11_i2c_scan` | I2C bus scan |
| `m12_ch422g` | IO expander bring-up, direction-flip cost |
| `m13_display` | RGB panel, bounce-buffer sweep |
| `m14_touch` | GT911, guided four-corner test |
| `m15_rtc` | PCF85063A, power-cut detection |
| `m16_sdcard` | microSD, clock sweep, the SD_CS hazard |
| `m17_rs485` | RS485 as far as one board goes |
| `m18_can` | CAN self-reception test |
| `m19_isolated_io` | isolated DI/DO with loopback bridges |
| `m20_lvgl`, `m20_lvgl_bench` | LVGL demo UI; LVGL's own benchmark |
| `m21_wifi_tls`, `m21_wifi_tls_noui` | WiFi + three TLS sessions, heap budget, with and without LVGL |
| `m22_config` | card configuration and the parser self-test |
| `m23_time_nonce` | SNTP, RTC, nonce across resets and power cuts |
| `m24_rest_sign` | Kraken REST signature against the published vector, then one live call |
| `m25_ws_public` | public WebSocket v2 |
| `m26_ws_private` | private WebSocket v2, token refresh on reconnect |
| `m27_ui` | the UI on the whole stack, without alarm evaluation, chart history, boot screen or time zone |
| `m27_ui_nonet` | the same with the network left off (isolation build) |
| **`m28_alarms`** | **the product**: everything above plus alarms, chart, boot screen, status screen, night mode |
| `m28_alarms_selftest` | the product plus a self-test that fires both outputs and reads them back through bridges DOUT0→DIN0, DOUT1→DIN1 |
| `m29_soak` | the product loop without the boot screen, plus a schedule of provoked faults and an on-glass Yes/No observation panel |
| `m32_first_start` | the product with a separate, initially empty settings record: goes through the first start without touching the real settings. Not a product build |
| `m30_setup_wifi` | the device's own setup WiFi with a page for the phone and QR codes on the glass; a test build that stores nothing and needs no card |

### CI and releases

`.forgejo/workflows/firmware.yml` builds `m28_alarms` from a clean
checkout on every push and keeps the result for 30 days as an artifact of
the run. It publishes nothing. On the GitHub mirror
`.github/workflows/release.yml` turns a tag `v*` into a release and the
flash page (`web/`); with a hyphen in the name (`v1.0.0-rc1`) it is a
pre-release and the page stays as it is.

```sh
git tag v1.0.0 && git push origin v1.0.0
```

CI proves that it builds, not that it works. Flash the commit and look at
the glass before tagging it.

### Two kinds of environment

`m27_ui` and everything that extends it (`m27_ui_nonet`, `m28_alarms`,
`m28_alarms_selftest`, `m29_soak`, `m30_setup_wifi`,
`m32_first_start`) set `custom_sdkconfig`. That makes
pioarduino rebuild the Arduino core's ESP-IDF libraries from source
(**HybridCompile**) with six keys the prebuilt core does not offer:

```
CONFIG_SPIRAM_FETCH_INSTRUCTIONS=y     code served from PSRAM
CONFIG_SPIRAM_RODATA=y                 constants served from PSRAM
CONFIG_LCD_RGB_RESTART_IN_VSYNC=n      no DMA restart at every VSYNC
CONFIG_LCD_RGB_ISR_IRAM_SAFE=y         panel ISR runs with the flash cache off
CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC=n
CONFIG_MBEDTLS_DEFAULT_MEM_ALLOC=y     TLS buffers in PSRAM
```

All earlier environments use the stock prebuilt libraries. Switching
between the two kinds makes pioarduino swap or rebuild the libraries,
which takes minutes — batch work by environment. Why each key is there:
`SPEC.md`, "The toolchain change, done: HybridCompile" and the sections
after it.

Those environments also run `build_info.py` before the build. It writes
`include/build_info.h` (gitignored) with the git revision and commit
date, which the boot screen and the status screen display.

---

## Architecture

```
src/
  board_pins.h        the pin map, as code
  drivers/            one module per peripheral or service; no product knowledge
  app/                the product: knows about Kraken and screens
  tests/mXX_*/        one main.cpp per milestone; the product's main is m28_alarms
include/
  lv_conf.h           LVGL configuration (derived from the v9.5.0 template, used with 9.6.1)
partitions/           copy of the core's default 16 MB partition table
web/                  the flash page and the script that puts it together
docs/                 links to schematic, datasheets and vendor code; kraken.conf.example
```

### Modules

`src/drivers/`

| Module | Role |
|---|---|
| `i2c_bus` | the one I2C bus (GPIO8/9, 400 kHz), every transaction under a recursive mutex |
| `ioexp_ch422g` | CH422G with shadow registers; `readPins()` is the explicit, costly input read |
| `display_rgb` | `esp_lcd` RGB panel, one or two PSRAM framebuffers, VSYNC diagnostics, backlight |
| `touch_gt911` | reset / address-latch sequence, polled point read |
| `lvgl_port` | LVGL display and input binding: partial mode by default, direct mode on two framebuffers for the product |
| `rtc_pcf85063` | time read/write, oscillator-stopped flag |
| `sdcard` | SPI mount at `/sd` with the chip select held through the expander |
| `config_store` | the settings in use, and the parser for `kraken.conf` and `alarms.conf`; never prints a secret |
| `settings_store` | the settings record in NVS: version, checksum, read-back after every write |
| `net_wifi` | station-mode association |
| `time_sync` | RTC seed, SNTP, RTC write-back, display time zone |
| `nonce` | Kraken's increasing nonce from a high-water mark in NVS |
| `kraken_rest` | REST signature and the signed `GetWebSocketsToken` call |
| `can_twai`, `rs485` | Phase-1 bus drivers, not used by the product |

`src/app/`

| Module | Role |
|---|---|
| `net_task` | the network task on core 0, and the mutex guarding the shared tables |
| `market` | public WebSocket: `ticker` per pair, `ohlc` for the charted pair |
| `account` | private WebSocket: `balances`; token fetch with backoff |
| `history` | chart candles: REST `OHLC` parsed as it streams, then live candles |
| `alarms` | alarm state machine, the two outputs, event history |
| `pairs` | the list of pairs Kraken trades, fetched for the search |
| `settings` | changes a setting: stored first, then used |
| `backup` | writes the settings to the card and reads them back |
| `restore` | the screen that loads settings from the card into flash |
| `setup_portal`, `setup_screen` | setup WiFi, its page, and the screens that go with it |
| `setup_check` | tests clock, prices and key after the setup, then stores the settings |
| `ui` | the tabs, status line, banner, hidden status screen |
| `kit` | colours, buttons, full-screen pages, and the shield for touches in the dark |
| `ui_alarms`, `ui_settings` | the Alarms and Settings tabs with their pages |
| `boot` | the boot screen |

### Tasks

| Task | Core | Does |
|---|---|---|
| Arduino loop | 1 | LVGL (`lvgl_port::handler()`, which also polls touch); once a second `alarms::evaluate()`, the boot-time network retry while it is pending, `ui::refresh()` and night mode; the 10 s serial report. The only task that writes the expander outputs. |
| `net` (`app/net_task`) | 0 | all socket I/O: the history fetch, both WebSockets, the token call. 10 KB stack, priority 1. |
| panel ISRs | — | VSYNC and bounce-buffer refill inside `esp_lcd` |

The two tasks share the market, account and history data under one
recursive mutex (`net_task::Lock`). The UI copies under the lock and
formats outside it. The UI never touches a socket: it queues a pair
(`market::setSymbols()`, `net_task::requestChart()`) and the network task
sends.

### Data flow

```
ws.kraken.com/v2        ticker, ohlc ──> market ──┐
api.kraken.com          /0/public/OHLC ─> history ┤
api.kraken.com          GetWebSocketsToken (signed, nonce from NVS)
        └──> ws-auth.kraken.com/v2  balances ──> account ──┤
                                                           ├─> ui (1 Hz) ─> LVGL ─> panel
                                         market ─> alarms ─┘       └─> DO0 / DO1
pool.ntp.org  SNTP ─> system clock (UTC) ─> RTC
```

- TLS everywhere, validated against the IDF certificate bundle.
- The token is fetched before the private socket is opened and again
  whenever that socket disconnects, so the REST session and the private
  socket never overlap. A failed fetch backs off from 5 s, doubling, to
  5 min.
- The chart history is fetched before either socket is opened; a later
  fetch (after a tap on a Market row) blocks the network task for its
  duration and the sockets wait.
- The nonce never comes from the RTC. Only an SNTP-synced clock may
  advance it; otherwise it counts up from the stored high-water mark.

### Display path

The product runs LVGL in direct mode on two PSRAM framebuffers: LVGL
renders into the back buffer, the port writes the touched rows back from
the CPU cache to PSRAM and switches the scanned buffer. Tables are grids
of labels so that one price tick redraws one cell. How this came about,
and what each piece fixed, is `SPEC.md` from "The flicker, and the day
it cost" onward.

---

## Where to find the rest

| Question | Place |
|---|---|
| A pin, a net, a component | `SPEC.md` hardware sections; `docs/README.md` links the schematic |
| Why something is the way it is | `SPEC.md` — dated, with the measurements |
| What was verified on hardware, and what was not | the "Measured on hardware" and "Not verified" blocks in `SPEC.md` |
| Working rules, code style, settled decisions | `CLAUDE.md` |
| What is in `docs/` and how far to trust it | `docs/README.md` |
| Card configuration template | `docs/kraken.conf.example` |

---

## License

MIT, see [LICENSE](LICENSE). The compiled firmware also contains
libraries under their own licences, among them the Arduino core and
WebSockets under LGPL-2.1: [THIRD-PARTY-LICENSES.txt](THIRD-PARTY-LICENSES.txt).

This is a private project, not affiliated with Kraken, Waveshare or
Espressif.
