#include "rs485.h"

#include <Arduino.h>
#include <HardwareSerial.h>

#include "board_pins.h"

namespace rs485 {
namespace {

HardwareSerial g_uart(1);
bool g_running = false;

}  // namespace

bool begin(uint32_t baud) {
  if (g_running) {
    return true;
  }
  g_uart.begin(baud, SERIAL_8N1, board::PIN_RS485_RX, board::PIN_RS485_TX);
  g_running = true;
  return true;
}

void end() {
  if (!g_running) {
    return;
  }
  g_uart.end();
  g_running = false;
}

size_t write(const uint8_t *data, size_t len) {
  return g_running ? g_uart.write(data, len) : 0;
}

size_t available() { return g_running ? g_uart.available() : 0; }

size_t read(uint8_t *out, size_t max) {
  if (!g_running) {
    return 0;
  }
  size_t n = 0;
  while (n < max && g_uart.available()) {
    out[n++] = static_cast<uint8_t>(g_uart.read());
  }
  return n;
}

void flush() {
  if (g_running) {
    g_uart.flush();
  }
}

int rawRxLevel() {
  pinMode(board::PIN_RS485_RX, INPUT);
  return digitalRead(board::PIN_RS485_RX);
}

}  // namespace rs485
