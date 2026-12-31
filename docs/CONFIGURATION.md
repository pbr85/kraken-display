# Configuration

The settings live in the **internal flash**: WiFi, Kraken key, watchlist,
alarms, chart, time zone, night mode. The device runs without a card.

## Setting it up with a phone

A device without settings opens a WiFi of its own and shows a QR code for
it. Scan it, tap the phone's "Sign in" message, choose the home WiFi, and
paste the Kraken key and private key (or skip them: prices only). The
display then tests WiFi, clock, prices and the key, each with its result
on the glass, and stores the settings. A rejected key is not stored, the
WiFi is; the key can be entered again or left out. The watchlist starts
with BTC, ETH and SOL in EUR; change it under Settings.

The setup WiFi has a new random password each time and closes after 10
minutes. The page itself is plain HTTP inside that WiFi.

## Changing them on the display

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

## Backup to a card

**Settings > SD card > Back up now** writes `/kraken-backup.conf` in the
format below, reads it back, and keeps the previous one as
`/kraken-backup.old`. WiFi password and Kraken key are left out unless
switched on for that backup: whoever has the card can read them.

## Loading them from a card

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
