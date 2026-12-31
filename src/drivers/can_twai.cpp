#include "can_twai.h"

#include <Arduino.h>
#include <driver/twai.h>
#include <string.h>

#include "board_pins.h"

namespace can {
namespace {

bool g_running = false;

bool timingFor(uint32_t kbps, twai_timing_config_t *out) {
  switch (kbps) {
    case 25:   *out = (twai_timing_config_t)TWAI_TIMING_CONFIG_25KBITS();   return true;
    case 50:   *out = (twai_timing_config_t)TWAI_TIMING_CONFIG_50KBITS();   return true;
    case 100:  *out = (twai_timing_config_t)TWAI_TIMING_CONFIG_100KBITS();  return true;
    case 125:  *out = (twai_timing_config_t)TWAI_TIMING_CONFIG_125KBITS();  return true;
    case 250:  *out = (twai_timing_config_t)TWAI_TIMING_CONFIG_250KBITS();  return true;
    case 500:  *out = (twai_timing_config_t)TWAI_TIMING_CONFIG_500KBITS();  return true;
    case 800:  *out = (twai_timing_config_t)TWAI_TIMING_CONFIG_800KBITS();  return true;
    case 1000: *out = (twai_timing_config_t)TWAI_TIMING_CONFIG_1MBITS();    return true;
    default: return false;
  }
}

}  // namespace

bool begin(uint32_t bitrate_kbps, bool self_test) {
  if (g_running) {
    end();
  }
  twai_timing_config_t timing;
  if (!timingFor(bitrate_kbps, &timing)) {
    return false;
  }
  twai_general_config_t general = TWAI_GENERAL_CONFIG_DEFAULT(
      static_cast<gpio_num_t>(board::PIN_CAN_TX),
      static_cast<gpio_num_t>(board::PIN_CAN_RX),
      self_test ? TWAI_MODE_NO_ACK : TWAI_MODE_NORMAL);
  twai_filter_config_t filter = TWAI_FILTER_CONFIG_ACCEPT_ALL();

  if (twai_driver_install(&general, &timing, &filter) != ESP_OK) {
    return false;
  }
  if (twai_start() != ESP_OK) {
    twai_driver_uninstall();
    return false;
  }
  g_running = true;
  return true;
}

void end() {
  if (!g_running) {
    return;
  }
  twai_stop();
  twai_driver_uninstall();
  g_running = false;
}

bool transmit(const Frame &f, uint32_t timeout_ms) {
  twai_message_t msg = {};
  msg.identifier = f.id;
  msg.data_length_code = f.len > 8 ? 8 : f.len;
  msg.extd = f.extended ? 1 : 0;
  msg.rtr = f.rtr ? 1 : 0;
  // Self-reception is what makes a lone node testable: without it the
  // controller transmits and then discards its own frame.
  msg.self = 1;
  memcpy(msg.data, f.data, msg.data_length_code);
  return twai_transmit(&msg, pdMS_TO_TICKS(timeout_ms)) == ESP_OK;
}

bool receive(Frame *out, uint32_t timeout_ms) {
  twai_message_t msg = {};
  if (twai_receive(&msg, pdMS_TO_TICKS(timeout_ms)) != ESP_OK) {
    return false;
  }
  out->id = msg.identifier;
  out->len = msg.data_length_code;
  out->extended = msg.extd != 0;
  out->rtr = msg.rtr != 0;
  memcpy(out->data, msg.data, out->len > 8 ? 8 : out->len);
  return true;
}

Stats stats() {
  Stats s = {};
  twai_status_info_t info = {};
  if (twai_get_status_info(&info) != ESP_OK) {
    s.state = "unavailable";
    return s;
  }
  s.msgs_to_tx = info.msgs_to_tx;
  s.msgs_to_rx = info.msgs_to_rx;
  s.tx_failed = info.tx_failed_count;
  s.rx_missed = info.rx_missed_count;
  s.arb_lost = info.arb_lost_count;
  s.bus_error = info.bus_error_count;
  s.tx_error_counter = info.tx_error_counter;
  s.rx_error_counter = info.rx_error_counter;
  switch (info.state) {
    case TWAI_STATE_STOPPED:   s.state = "stopped"; break;
    case TWAI_STATE_RUNNING:   s.state = "running"; break;
    case TWAI_STATE_BUS_OFF:   s.state = "bus-off"; break;
    case TWAI_STATE_RECOVERING: s.state = "recovering"; break;
    default:                   s.state = "unknown"; break;
  }
  return s;
}

bool recoverFromBusOff() {
  twai_status_info_t info = {};
  if (twai_get_status_info(&info) != ESP_OK ||
      info.state != TWAI_STATE_BUS_OFF) {
    return false;
  }
  return twai_initiate_recovery() == ESP_OK;
}

}  // namespace can
