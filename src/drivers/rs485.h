// RS485 via an SP3485EN with hardware automatic direction control.
//
// This is the simplest driver in the project, and deliberately so. There is
// **no direction control line** on this board — not a GPIO, not an expander
// bit. DE and RE are tied together and driven from the TX line through an
// 8050 transistor, and the transceiver's DI input is tied to GND:
//
//   GPIO44 (TX) --[R68 100R]--> base of S1 (NPN)
//                                collector --+-- DE (3) -- RE (2)
//                                            +-- 4.7K (R67) to 3V3
//   DI (4) -- GND
//
// TX high turns S1 on, pulling DE/RE low: receive. TX low releases them high:
// transmit, and because DI is grounded the driver puts a dominant 0 on the
// bus. Idle is held by the R63/R70 bias network. The bus therefore mirrors TX
// with no firmware involvement at all.
//
// Consequences worth stating, because they are easy to get wrong:
//
//  - Do NOT use the UART driver's half-duplex RS485 mode. It exists to drive
//    a DE pin, and there is no DE pin to drive.
//  - RE is tied to DE, so **the receiver is disabled while transmitting**.
//    There is no local echo; a lone board cannot hear itself.
//  - GPIO43/44 are the module's UART0 pads. Logging must stay on USB-CDC, and
//    the ROM bootloader's UART0 chatter goes out on the RS485 bus at boot.
//    That is expected behaviour on this board, not a fault.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace rs485 {

// Uses UART1 through the GPIO matrix. UART0's peripheral is left alone even
// though these are its default pads.
bool begin(uint32_t baud = 115200);
void end();

size_t write(const uint8_t *data, size_t len);
size_t available();
size_t read(uint8_t *out, size_t max);
void flush();

// Reads the RX pin as a plain GPIO, for checking the line's resting state
// before the UART takes it over. Only valid before begin() or after end().
int rawRxLevel();

}  // namespace rs485
