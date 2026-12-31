// Board pin map for the Waveshare ESP32-S3-Touch-LCD-4.3B.
//
// Generated from the GPIO table in SPEC.md, which was verified against the
// schematic's embedded netlist, its rendered component symbols, and its own
// GPIO-allocation table. SPEC.md is the source of truth; this header is the
// C++ projection of it. Change SPEC.md first.
//
// Every usable module pin is allocated — there are no spare GPIOs. The only
// free lines on the whole board are CH422G EXIO6/EXIO7 and OC2/OC3.

#pragma once

#include <stdint.h>

namespace board {

// ---------------------------------------------------------------------------
// I2C — one bus, four devices. Mutex-guarded; see drivers/i2c_bus.
// ---------------------------------------------------------------------------
constexpr int8_t PIN_I2C_SDA = 8;
constexpr int8_t PIN_I2C_SCL = 9;
constexpr uint32_t I2C_FREQ_HZ = 400000;

// The CH422G has no device address: the I2C address byte *is* the command,
// so it answers on four distinct addresses (and squats 0x20-0x27 + 0x30-0x3F).
constexpr uint8_t I2C_ADDR_CH422G_SET = 0x24;  // write system parameter byte
constexpr uint8_t I2C_ADDR_CH422G_OC = 0x23;   // write OC3..OC0
constexpr uint8_t I2C_ADDR_CH422G_IO = 0x38;   // write IO7..IO0
constexpr uint8_t I2C_ADDR_CH422G_RD = 0x26;   // read IO7..IO0
constexpr uint8_t I2C_ADDR_RTC = 0x51;         // PCF85063A
constexpr uint8_t I2C_ADDR_TOUCH = 0x5D;       // GT911, address latched at reset

// ---------------------------------------------------------------------------
// Display — ST7262, 800x480 RGB565, 16-bit parallel RGB.
// DISP/backlight and reset are NOT GPIOs; see the CH422G block below.
// ---------------------------------------------------------------------------
constexpr uint16_t LCD_H_RES = 800;
constexpr uint16_t LCD_V_RES = 480;

constexpr int8_t PIN_LCD_HSYNC = 46;
constexpr int8_t PIN_LCD_VSYNC = 3;
constexpr int8_t PIN_LCD_DE = 5;
constexpr int8_t PIN_LCD_PCLK = 7;
constexpr int8_t PIN_LCD_DISP = -1;  // on the expander, not a GPIO

// esp_lcd data index -> GPIO. The panel's low colour bits are physically
// absent on the FPC (R0-R2, G0-G1, B0-B2 unconnected), so the wired lines are
// B3-B7 / G2-G7 / R3-R7 in that order.
constexpr int8_t PIN_LCD_DATA[16] = {
    14,  // D0  = B3
    38,  // D1  = B4
    18,  // D2  = B5
    17,  // D3  = B6
    10,  // D4  = B7
    39,  // D5  = G2
    0,   // D6  = G3   (also the BOOT button)
    45,  // D7  = G4   (strapping pin, 10K pull-down)
    48,  // D8  = G5
    47,  // D9  = G6
    21,  // D10 = G7
    1,   // D11 = R3
    2,   // D12 = R4
    42,  // D13 = R5
    41,  // D14 = R6
    40,  // D15 = R7
};

// Vendor board profile values (ESP32_Display_Panel). 800x480 runs at 16 MHz;
// the wiki's 21 MHz figure is for the 1024x600 variant of this board.
constexpr uint32_t LCD_PCLK_HZ = 16000000;
constexpr uint16_t LCD_HSYNC_PULSE_WIDTH = 4;
constexpr uint16_t LCD_HSYNC_BACK_PORCH = 8;
constexpr uint16_t LCD_HSYNC_FRONT_PORCH = 8;
constexpr uint16_t LCD_VSYNC_PULSE_WIDTH = 4;
constexpr uint16_t LCD_VSYNC_BACK_PORCH = 8;
constexpr uint16_t LCD_VSYNC_FRONT_PORCH = 8;
constexpr bool LCD_PCLK_ACTIVE_NEG = true;  // data latched on the falling edge

// ---------------------------------------------------------------------------
// Touch — GT911 on the shared I2C bus. Reset is an expander bit; the INT line
// doubles as the address-select strap while reset is released.
// ---------------------------------------------------------------------------
constexpr int8_t PIN_TOUCH_INT = 4;  // active low
constexpr int8_t PIN_TOUCH_RST = -1; // on the expander, not a GPIO

// ---------------------------------------------------------------------------
// RTC — PCF85063A, battery-backed from the Li cell through a Schottky OR.
// ---------------------------------------------------------------------------
constexpr int8_t PIN_RTC_INT = 6;

// ---------------------------------------------------------------------------
// microSD — SPI, 1-bit (the socket's D1/D2 are unconnected, so no SDIO).
// Chip select is an expander bit and is held low for the life of the mount:
// the card is the only device on this bus, so it never needs toggling.
// ---------------------------------------------------------------------------
constexpr int8_t PIN_SD_MOSI = 11;
constexpr int8_t PIN_SD_SCK = 12;
constexpr int8_t PIN_SD_MISO = 13;
constexpr int8_t PIN_SD_CS = -1;  // on the expander, not a GPIO
// The socket's card-detect pin is tied to GND, so insertion and removal are
// invisible to the MCU — the only way to notice is a failing transaction.

// ---------------------------------------------------------------------------
// CAN — TJA1051T/3, VIO on 3V3 so the logic pins are 3.3 V native. The silent
// pin is strapped to GND, so there is no software standby.
// ---------------------------------------------------------------------------
constexpr int8_t PIN_CAN_TX = 15;
constexpr int8_t PIN_CAN_RX = 16;

// ---------------------------------------------------------------------------
// RS485 — SP3485EN with hardware auto-direction: DE/RE is driven from the TX
// line through a transistor and DI is tied to GND, so there is no direction
// control line anywhere. Open a plain UART; do NOT use the driver's
// half-duplex RS485 mode, it has nothing to drive.
//
// These are the module's UART0 pads (TXD0/RXD0), which is why logging must
// stay on USB-CDC. The ROM bootloader's UART0 chatter goes out on the RS485
// bus at every boot; that is expected, not a fault.
// ---------------------------------------------------------------------------
constexpr int8_t PIN_RS485_TX = 44;
constexpr int8_t PIN_RS485_RX = 43;

// ---------------------------------------------------------------------------
// CH422G expander bits. Reachable only over I2C — none of these is a GPIO.
//
// IO_OE is global, not per-pin: reading DI0/DI1 necessarily tri-states
// CTP_RST, DISP, LCD_RST and SD_CS for the duration. See SPEC.md.
// ---------------------------------------------------------------------------
constexpr uint8_t EXIO_DI0 = 0;       // isolated digital input, active low
constexpr uint8_t EXIO_TOUCH_RST = 1; // GT911 reset
constexpr uint8_t EXIO_DISP = 2;      // panel DISP *and* backlight enable, active high
constexpr uint8_t EXIO_LCD_RST = 3;   // panel reset
constexpr uint8_t EXIO_SD_CS = 4;     // active low
constexpr uint8_t EXIO_DI1 = 5;       // isolated digital input, active low
// EXIO6, EXIO7 unconnected — the only free expander IO on the board.

constexpr uint8_t EXOC_DO0 = 0;  // isolated open-drain output
constexpr uint8_t EXOC_DO1 = 1;
// OC2, OC3 unconnected.

// ---------------------------------------------------------------------------
// Buttons
// ---------------------------------------------------------------------------
// BOOT (K2) pulls GPIO0 low — which is also the panel's G3 line, so holding
// it while the display runs corrupts one green bit. RESET (K1) pulls EN low
// and is not visible to software.
constexpr int8_t PIN_BOOT_BUTTON = 0;

}  // namespace board
