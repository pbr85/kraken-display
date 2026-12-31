# Kraken Display

A small touch display for your desk that shows live Kraken prices, your
portfolio and a chart, and tells you when a price passes a level you chose.
It can only read your account. It cannot trade.

![The Chart screen: Bitcoin in euros over 30 days](docs/images/chart.png)

## Install

You need a **Waveshare ESP32-S3-Touch-LCD-4.3B**, a USB cable that carries
data, and a computer with Chrome, Edge or Firefox. No other board works.

1. Connect the display by USB.
2. Open **[the install page](https://pbr85.github.io/kraken-display/)** and
   press Install.
3. Scan the QR code on the display with your phone, choose your WiFi and
   paste your Kraken key. You can skip the key: prices, chart and alarms
   work without it.

The same page updates a display later. Your settings stay unless you switch
on "Erase device".

## What it does

| | |
|---|---|
| ![Market: four pairs with price, bid, ask and 24 h change](docs/images/market.png) | ![Alarms: three armed price alarms](docs/images/alarms.png) |
| **Market.** Up to 8 pairs from everything Kraken trades. Tap one to see its chart. | **Alarms.** Above or below a level. An alarm shows on the display and can also switch one of the board's two outputs. |
| ![Focus: one large Bitcoin price with its 24 h change](docs/images/focus.png) | ![Settings: watchlist, phone setup, chart, currency, time zone, night mode, SD card, erase](docs/images/settings.png) |
| **Focus.** One price, large, with its last 24 hours. | **Settings.** Everything short is set on the display, long passwords and keys on your phone. |

Also: a **Portfolio** tab with your balances valued in one currency, a
**chart** from 12 hours to 2 years, and a **night mode** that turns the
display dark and lights it again when an alarm fires.

The pictures are drawn by the display's own software with sample settings.

## Your Kraken key

Create a key at kraken.com with **"Query Funds"** and **"WebSocket
interface"** and nothing else. With only these, a stolen key cannot trade or
withdraw.

- Your phone sends the key straight to the display, over a WiFi the display
  opens for the setup. The display talks to Kraken and to a time server, to
  nobody else.
- The key is stored on the display **unencrypted**. Whoever has the display
  can read it. If you lose it, delete the key at kraken.com.

## Backup

A microSD card is optional. **Settings > SD card** saves your settings to it
and loads them again. WiFi password and Kraken key are left out unless you
switch them on, because anyone with the card could read them.

## Good to know

- Alarms are a convenience, not a safety net: without power, WiFi or Kraken
  there is no alarm.
- The setup was tested with an Android phone. An iPhone should work, but
  nobody has tried it yet.
- The backlight is on or off; the board cannot dim it.

## Build it yourself

With [PlatformIO](https://platformio.org/) Core 6.2 or newer:

```sh
pio run -e m28_alarms -t upload
```

- [Development](docs/DEVELOPMENT.md): build, architecture, behaviour in
  detail, flashing with esptool
- [Configuration](docs/CONFIGURATION.md): all settings and the file on the
  card
- [SPEC.md](SPEC.md): hardware map and lab record, with every measurement
  and decision

## License

MIT, see [LICENSE](LICENSE). The compiled firmware also contains libraries
under their own licences, two of them LGPL-2.1:
[THIRD-PARTY-LICENSES.txt](THIRD-PARTY-LICENSES.txt).

This is a private project, not affiliated with Kraken, Waveshare or
Espressif.
