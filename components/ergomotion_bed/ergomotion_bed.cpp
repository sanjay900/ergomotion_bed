#include "ergomotion_bed.h"

#include "esphome/core/log.h"

#include <cinttypes>
#include <cmath>
#include <cstring>

#include <driver/gpio.h>
#include <driver/uart.h>
#include <esp_idf_version.h>
#include <esp_rom_gpio.h>
#include <soc/gpio_sig_map.h>

namespace esphome {
namespace ergomotion_bed {

static const char *const TAG = "ergomotion_bed";

// UART1 exists on every ESP32 variant and is not used by the logger.
static const uart_port_t BED_UART = UART_NUM_1;
static const int RX_RING_SIZE = 512;
static const uint32_t STALE_PARTIAL_MS = 50;  // drop half-received frames after this gap
static const uint32_t CONNECTED_TIMEOUT_MS = 2000;
// Bed broadcasts every ~139 ms. If we miss our slot after a frame (loop was busy),
// skip that cycle rather than risk colliding with the next broadcast.
static const uint32_t TX_WINDOW_MS = 80;
// If the bed is silent (not broadcasting), still send commands at this rate.
static const uint32_t SILENT_TX_INTERVAL_MS = 140;

static uint8_t sum8(const uint8_t *data, size_t len) {
  uint8_t s = 0;
  for (size_t i = 0; i < len; i++)
    s += data[i];
  return s;
}

// Small self-contained hex formatter ("05 01 00 ..."), independent of the
// ESPHome version's string helpers.
struct Hex {
  char buf[MAX_FRAME_PAYLOAD * 3 + 10];
  Hex(const uint8_t *data, size_t len) {
    static const char *const DIGITS = "0123456789ABCDEF";
    size_t o = 0;
    for (size_t i = 0; i < len && o + 3 < sizeof(buf); i++) {
      buf[o++] = DIGITS[data[i] >> 4];
      buf[o++] = DIGITS[data[i] & 0x0F];
      buf[o++] = ' ';
    }
    buf[o ? o - 1 : 0] = '\0';
  }
  const char *c_str() const { return buf; }
};

// =============================================================================
// ErgomotionBed
// =============================================================================

void ErgomotionBed::setup() {
  const auto gpio = static_cast<gpio_num_t>(this->pin_->get_pin());

  uart_config_t cfg{};
  cfg.baud_rate = 38400;
  cfg.data_bits = UART_DATA_8_BITS;
  cfg.parity = UART_PARITY_EVEN;
  cfg.stop_bits = UART_STOP_BITS_1;
  cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
#if ESP_IDF_VERSION_MAJOR >= 5
  cfg.source_clk = UART_SCLK_DEFAULT;
#else
  cfg.source_clk = UART_SCLK_APB;
#endif

  esp_err_t err = uart_driver_install(BED_UART, RX_RING_SIZE, 0, 0, nullptr, 0);
  if (err == ESP_OK)
    err = uart_param_config(BED_UART, &cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "UART init failed: %s", esp_err_to_name(err));
    this->mark_failed();
    return;
  }
  // Hand received bytes to the ring buffer after ~3 idle character times
  // instead of the default 10, so frame ends are seen promptly.
  uart_set_rx_timeout(BED_UART, 3);

  // ---- Single-wire half duplex ----
  // Configure the pad as open-drain output + input, then route BOTH the UART
  // TX output signal and the UART RX input signal to the same pad through the
  // GPIO matrix. TX can only pull the line low (exactly what the Schottky diode
  // did); the bed's own pull-up returns it high. We hear our own transmissions
  // as an echo, which is used as a wiring/collision check.
  // Order matters: gpio_set_direction() re-routes the pad to plain GPIO output,
  // so the matrix connections must come after it.
  gpio_reset_pin(gpio);
  gpio_set_direction(gpio, GPIO_MODE_INPUT_OUTPUT_OD);
  gpio_set_pull_mode(gpio, GPIO_PULLUP_ONLY);  // weak backup; bed provides the real pull-up
  esp_rom_gpio_connect_out_signal(gpio, U1TXD_OUT_IDX, false, false);
  esp_rom_gpio_connect_in_signal(gpio, U1RXD_IN_IDX, false);

  uart_flush_input(BED_UART);
  this->uart_ok_ = true;
  if (this->connected_sensor_ != nullptr)
    this->connected_sensor_->publish_state(false);
}

void ErgomotionBed::dump_config() {
  ESP_LOGCONFIG(TAG, "Ergomotion / Keeson bed (single-wire UART1, 38400 8E1)");
  LOG_PIN("  Pin: ", this->pin_);
  ESP_LOGCONFIG(TAG, "  TX delay: %" PRIu32 " ms", this->tx_delay_ms_);
  ESP_LOGCONFIG(TAG, "  Stop duration: %" PRIu32 " ms", this->stop_duration_ms_);
  ESP_LOGCONFIG(TAG, "  Preset start timeout: %" PRIu32 " ms", this->preset_start_timeout_ms_);
  ESP_LOGCONFIG(TAG, "  Covers: %u", (unsigned) this->covers_.size());
  LOG_SENSOR("  ", "Head position", this->head_position_sensor_);
  LOG_SENSOR("  ", "Foot position", this->foot_position_sensor_);
  LOG_SENSOR("  ", "Head load", this->head_load_sensor_);
  LOG_SENSOR("  ", "Foot load", this->foot_load_sensor_);
  LOG_BINARY_SENSOR("  ", "Preset moving", this->preset_moving_sensor_);
  LOG_BINARY_SENSOR("  ", "Connected", this->connected_sensor_);
  if (this->is_failed())
    ESP_LOGE(TAG, "  UART setup FAILED");
}

void ErgomotionBed::loop() {
  if (!this->uart_ok_)
    return;
  this->read_bus_(millis());
  // Take the timestamp AFTER parsing: frame handlers stamp times with millis(),
  // and an earlier `now` would make (now - stamp) underflow.
  const uint32_t now = millis();

  // Connection state
  bool connected = this->last_bed_frame_ms_ != 0 && (now - this->last_bed_frame_ms_) < CONNECTED_TIMEOUT_MS;
  if (connected != this->connected_) {
    this->connected_ = connected;
    ESP_LOGI(TAG, "Bed %s", connected ? "connected" : "not responding");
    if (this->connected_sensor_ != nullptr)
      this->connected_sensor_->publish_state(connected);
  }

  Payload payload{};
  bool want_tx = this->build_payload_(now, payload);

  // Run the loop fast while commanding so we hit the gap after each broadcast.
  if (!want_tx) {
    this->high_freq_.stop();
    return;
  }
  this->high_freq_.start();

  bool send = false;
  if (this->connected_) {
    // Inject once per bed broadcast, in the quiet gap after it.
    if (this->tx_slot_open_) {
      if (now - this->last_bed_frame_ms_ > TX_WINDOW_MS) {
        this->tx_slot_open_ = false;  // missed this gap; wait for the next frame
      } else if (now - this->last_rx_ms_ >= this->tx_delay_ms_) {
        size_t pending = 0;
        uart_get_buffered_data_len(BED_UART, &pending);
        if (pending == 0 && this->rx_len_ == 0)
          send = true;
      }
    }
  } else if (now - this->last_tx_ms_ >= SILENT_TX_INTERVAL_MS && now - this->last_rx_ms_ >= this->tx_delay_ms_) {
    send = true;
  }

  if (send) {
    this->tx_slot_open_ = false;
    this->transmit_(payload);
    this->last_tx_ms_ = now;
  }
}

void ErgomotionBed::read_bus_(uint32_t now) {
  bool got = false;
  while (true) {
    if (this->rx_len_ >= RX_BUF_SIZE) {
      // Unreachable: after process_buffer_() at most one partial frame
      // (< MAX_FRAME_LEN bytes) remains. Defensive reset.
      this->bad_frame_count_++;
      this->rx_len_ = 0;
    }
    const int n = uart_read_bytes(BED_UART, this->rx_buf_ + this->rx_len_, RX_BUF_SIZE - this->rx_len_, 0);
    if (n <= 0)
      break;
    this->rx_len_ += n;
    got = true;
    this->process_buffer_();
  }
  if (got) {
    this->last_rx_ms_ = now;
  } else if (this->rx_len_ > 0 && now - this->last_rx_ms_ > STALE_PARTIAL_MS) {
    ESP_LOGV(TAG, "Dropping %u stale bytes", (unsigned) this->rx_len_);
    this->bad_frame_count_++;
    this->rx_len_ = 0;
  }
}

// Frame: [len][src][payload: len bytes][crc], total = len + 3,
// valid when the 8-bit sum of all bytes (including crc) == 0xFF.
void ErgomotionBed::process_buffer_() {
  size_t pos = 0;
  while (pos < this->rx_len_) {
    const uint8_t len = this->rx_buf_[pos];
    if (len == 0 || len > MAX_FRAME_PAYLOAD) {
      pos++;
      this->bad_frame_count_++;
      continue;
    }
    const size_t total = size_t(len) + 3;
    if (this->rx_len_ - pos < total)
      break;  // wait for more bytes
    const uint8_t *f = this->rx_buf_ + pos;
    if (sum8(f, total) != 0xFF) {
      pos++;  // resync one byte later
      this->bad_frame_count_++;
      continue;
    }
    this->handle_frame_(f, total);
    pos += total;
  }
  if (pos > 0) {
    this->rx_len_ -= pos;
    memmove(this->rx_buf_, this->rx_buf_ + pos, this->rx_len_);
  }
}

void ErgomotionBed::handle_frame_(const uint8_t *f, size_t len) {
  ESP_LOGVV(TAG, "RX %s", Hex(f, len).c_str());
  const uint8_t src = f[1];
  if (src == ADDR_BED) {
    this->last_bed_frame_ms_ = millis();
    this->tx_slot_open_ = true;
    if (this->awaiting_echo_) {
      // A full bed frame arrived after our transmission without hearing it back.
      this->awaiting_echo_ = false;
      if (!this->echo_warned_ && this->tx_count_ >= 10 && this->echo_count_ == 0) {
        this->echo_warned_ = true;
        ESP_LOGW(TAG, "Not hearing our own transmissions on the bus - check wiring / pin");
      }
    }
    this->handle_status_(f, len);
  } else if (src == ADDR_REMOTE) {
    if (this->awaiting_echo_) {
      this->awaiting_echo_ = false;
      if (len == sizeof(this->last_tx_) && memcmp(f, this->last_tx_, len) == 0) {
        this->echo_count_++;
      } else {
        this->echo_mismatch_count_++;
        ESP_LOGD(TAG, "Echo mismatch (collision?) got %s", Hex(f, len).c_str());
      }
    } else {
      ESP_LOGV(TAG, "Foreign transmitter frame: %s", Hex(f, len).c_str());
    }
  } else {
    ESP_LOGD(TAG, "Frame from unknown address 0x%02X: %s", src, Hex(f, len).c_str());
  }
}

void ErgomotionBed::handle_status_(const uint8_t *f, size_t len) {
  if (len < 27) {
    ESP_LOGV(TAG, "Short status frame (%u bytes): %s", (unsigned) len, Hex(f, len).c_str());
    return;
  }
  const uint32_t now = millis();
  const uint8_t remote_mask = f[2];  // buttons currently active (remote or us)
  const uint8_t flags = f[11];
  const uint16_t head_pos = encode_uint16(f[19], f[18]);
  const uint16_t foot_pos = encode_uint16(f[21], f[20]);
  const uint16_t head_load = encode_uint16(f[23], f[22]);
  const uint16_t foot_load = encode_uint16(f[25], f[24]);
  const bool autonomous = flags & FLAG_AUTONOMOUS;

  // Log changes in the not-yet-understood bytes to help map light/massage/etc.
  // Unknown bytes are 3..17 and 26..len-2 (everything but positions/loads/crc).
  const bool unknown_changed = len != this->last_status_len_ ||
                               memcmp(f + 3, this->last_status_ + 3, 15) != 0 ||
                               memcmp(f + 26, this->last_status_ + 26, len - 27) != 0;
  if (unknown_changed) {
    ESP_LOGD(TAG, "Status bytes 3-17: %s", Hex(f + 3, 15).c_str());
    memcpy(this->last_status_, f, len);
    this->last_status_len_ = len;
  }

  auto pub = [](sensor::Sensor *s, int32_t &last, uint16_t v) {
    if (s != nullptr && last != v) {
      last = v;
      s->publish_state(v);
    }
  };
  pub(this->head_position_sensor_, this->last_head_pos_, head_pos);
  pub(this->foot_position_sensor_, this->last_foot_pos_, foot_pos);
  pub(this->head_load_sensor_, this->last_head_load_, head_load);
  pub(this->foot_load_sensor_, this->last_foot_load_, foot_load);
  if (this->preset_moving_sensor_ != nullptr)
    this->preset_moving_sensor_->publish_state(autonomous);

  for (auto *c : this->covers_) {
    c->on_status(c->get_motor() == Motor::HEAD ? head_pos : foot_pos, remote_mask, now);
  }

  // A preset is only sent until the bed takes over and moves by itself.
  if (this->preset_ != Preset::NONE && autonomous) {
    ESP_LOGD(TAG, "Bed is executing preset autonomously");
    this->preset_ = Preset::NONE;
  }
}

bool ErgomotionBed::build_payload_(uint32_t now, Payload &out) {
  out.fill(0);

  if (this->preset_ != Preset::NONE) {
    if (now - this->preset_start_ms_ > this->preset_start_timeout_ms_) {
      ESP_LOGW(TAG, "Bed did not start preset within %" PRIu32 " ms", this->preset_start_timeout_ms_);
      this->preset_ = Preset::NONE;
    } else {
      if (this->preset_ == Preset::ZERO_G)
        out[1] = MASK_ZERO_G;
      else
        out[3] = MASK_FLAT;
      return true;
    }
  }

  if (this->raw_active_) {
    if ((int32_t) (now - this->raw_until_ms_) >= 0) {
      this->raw_active_ = false;
    } else {
      out = this->raw_payload_;
      return true;
    }
  }

  uint8_t mask = 0;
  for (auto *c : this->covers_)
    mask |= c->get_mask(now);
  if (mask != 0) {
    out[0] = mask;
    return true;
  }

  if (this->stop_active_) {
    if ((int32_t) (now - this->stop_until_ms_) >= 0) {
      this->stop_active_ = false;
    } else {
      return true;  // all-zero = full stop
    }
  }
  return false;
}

void ErgomotionBed::transmit_(const Payload &payload) {
  uint8_t *p = this->last_tx_;
  p[0] = 0x05;
  p[1] = ADDR_REMOTE;
  for (size_t i = 0; i < 5; i++)
    p[2 + i] = payload[i];
  p[7] = ~sum8(p, 7);
  uart_write_bytes(BED_UART, reinterpret_cast<const char *>(p), sizeof(this->last_tx_));
  this->awaiting_echo_ = true;
  this->tx_count_++;
  ESP_LOGV(TAG, "TX %s", Hex(p, sizeof(this->last_tx_)).c_str());
}

void ErgomotionBed::cancel_covers_() {
  for (auto *c : this->covers_)
    c->cancel();
}

void ErgomotionBed::stop() {
  ESP_LOGD(TAG, "Stop");
  this->preset_ = Preset::NONE;
  this->raw_active_ = false;
  this->cancel_covers_();
  this->stop_active_ = true;
  this->stop_until_ms_ = millis() + this->stop_duration_ms_;
}

void ErgomotionBed::request_trailing_stop() {
  this->stop_active_ = true;
  this->stop_until_ms_ = millis() + this->stop_duration_ms_;
}

void ErgomotionBed::start_preset(Preset preset) {
  ESP_LOGD(TAG, "Preset %s", preset == Preset::ZERO_G ? "Zero-G" : preset == Preset::FLAT ? "Flat" : "none");
  this->raw_active_ = false;
  this->stop_active_ = false;
  this->cancel_covers_();
  this->preset_ = preset;
  this->preset_start_ms_ = millis();
}

void ErgomotionBed::send_raw(const Payload &payload, uint32_t duration_ms) {
  ESP_LOGD(TAG, "Raw %s for %" PRIu32 " ms", Hex(payload.data(), payload.size()).c_str(), duration_ms);
  this->preset_ = Preset::NONE;
  this->stop_active_ = false;
  this->cancel_covers_();
  this->raw_payload_ = payload;
  this->raw_until_ms_ = millis() + duration_ms;
  this->raw_active_ = true;
}

// =============================================================================
// ErgomotionCover
// =============================================================================

cover::CoverTraits ErgomotionCover::get_traits() {
  cover::CoverTraits traits;
  traits.set_supports_position(this->has_max_);
  traits.set_supports_stop(true);
  traits.set_supports_toggle(false);
  traits.set_is_assumed_state(false);
  return traits;
}

float ErgomotionCover::raw_to_pos_(uint16_t raw) const {
  if (!this->has_max_)
    return raw > this->min_pos_ ? cover::COVER_OPEN : cover::COVER_CLOSED;
  float p = float(int32_t(raw) - int32_t(this->min_pos_)) / float(this->max_pos_ - this->min_pos_);
  return clamp(p, 0.0f, 1.0f);
}

void ErgomotionCover::publish_(cover::CoverOperation op) {
  float pos = this->have_pos_ ? this->raw_to_pos_(this->raw_pos_) : this->position;
  if (this->raise_number_ != nullptr && this->have_pos_) {
    const int pct = int(lroundf(pos * 100.0f));
    if (pct != this->last_raise_pct_) {
      this->last_raise_pct_ = pct;
      this->raise_number_->publish_state(pct);
    }
  }
  if (op == this->current_operation && pos == this->position)
    return;
  this->current_operation = op;
  this->position = pos;
  this->publish_state(false);  // don't wear flash with ~7 Hz updates
}

void ErgomotionCover::control(const cover::CoverCall &call) {
  if (call.get_stop()) {
    this->parent_->stop();
    return;
  }
  auto pos = call.get_position();
  if (!pos.has_value())
    return;
  const float p = *pos;
  if (p >= cover::COVER_OPEN) {
    this->start_(+1, false, 0);
  } else if (p <= cover::COVER_CLOSED) {
    this->start_(-1, false, 0);
  } else if (this->has_max_) {
    const uint16_t target = this->min_pos_ + uint16_t(lroundf(p * float(this->max_pos_ - this->min_pos_)));
    if (!this->have_pos_) {
      ESP_LOGW(TAG, "No position from bed yet; ignoring set_position");
      return;
    }
    if (target == this->raw_pos_)
      return;
    this->start_(target > this->raw_pos_ ? +1 : -1, true, target);
  }
}

void ErgomotionCover::start_(int8_t dir, bool has_target, uint16_t target) {
  this->parent_->cancel_preset();
  this->dir_ = dir;
  this->has_target_ = has_target;
  this->target_ = target;
  this->start_ms_ = millis();
  this->last_change_ms_ = this->start_ms_;
  ESP_LOGD(TAG, "%s %s (target raw %d)", this->motor_ == Motor::HEAD ? "Head" : "Foot", dir > 0 ? "up" : "down",
           has_target ? int(target) : -1);
  this->publish_(dir > 0 ? cover::COVER_OPERATION_OPENING : cover::COVER_OPERATION_CLOSING);
}

void ErgomotionCover::finish_(const char *reason) {
  ESP_LOGD(TAG, "%s stopped (%s)", this->motor_ == Motor::HEAD ? "Head" : "Foot", reason);
  this->dir_ = 0;
  this->parent_->request_trailing_stop();
  this->publish_(cover::COVER_OPERATION_IDLE);
}

void ErgomotionCover::cancel() {
  if (this->dir_ == 0)
    return;
  this->dir_ = 0;
  this->publish_(cover::COVER_OPERATION_IDLE);
}

void ErgomotionRaiseNumber::control(float value) {
  // Don't publish the target: the slider follows the real position as the
  // motor moves. 0 and 100 drive to the end of travel like close/open.
  this->cover_->make_call().set_position(value / 100.0f).perform();
}

uint8_t ErgomotionCover::get_mask(uint32_t now) {
  if (this->dir_ == 0)
    return 0;
  if (now - this->start_ms_ > this->travel_timeout_ms_) {
    this->finish_("travel timeout");
    return 0;
  }
  if (now - this->last_change_ms_ > this->stall_timeout_ms_ && now - this->start_ms_ > this->stall_timeout_ms_) {
    this->finish_("end of travel");
    return 0;
  }
  if (this->motor_ == Motor::HEAD)
    return this->dir_ > 0 ? MASK_HEAD_UP : MASK_HEAD_DOWN;
  return this->dir_ > 0 ? MASK_FOOT_UP : MASK_FOOT_DOWN;
}

void ErgomotionCover::on_status(uint16_t raw_pos, uint8_t remote_mask, uint32_t now) {
  if (!this->have_pos_ || raw_pos != this->raw_pos_) {
    this->last_change_ms_ = now;
    this->raw_pos_ = raw_pos;
    this->have_pos_ = true;
  }

  if (this->dir_ != 0) {
    if (this->has_target_ && ((this->dir_ > 0 && raw_pos >= this->target_) ||
                              (this->dir_ < 0 && raw_pos <= this->target_))) {
      this->finish_("target reached");
      return;
    }
    this->publish_(this->dir_ > 0 ? cover::COVER_OPERATION_OPENING : cover::COVER_OPERATION_CLOSING);
    return;
  }

  // Not commanded by us: reflect the physical remote's button state.
  const uint8_t up = this->motor_ == Motor::HEAD ? MASK_HEAD_UP : MASK_FOOT_UP;
  const uint8_t down = this->motor_ == Motor::HEAD ? MASK_HEAD_DOWN : MASK_FOOT_DOWN;
  cover::CoverOperation op = cover::COVER_OPERATION_IDLE;
  if (remote_mask & up)
    op = cover::COVER_OPERATION_OPENING;
  else if (remote_mask & down)
    op = cover::COVER_OPERATION_CLOSING;
  this->publish_(op);
}

// =============================================================================
// ErgomotionButton
// =============================================================================

void ErgomotionButton::press_action() {
  switch (this->type_) {
    case ButtonType::ZERO_G:
      this->parent_->start_preset(Preset::ZERO_G);
      break;
    case ButtonType::FLAT:
      this->parent_->start_preset(Preset::FLAT);
      break;
    case ButtonType::STOP:
      this->parent_->stop();
      break;
  }
}

}  // namespace ergomotion_bed
}  // namespace esphome
