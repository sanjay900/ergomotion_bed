#pragma once

#include <array>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/cover/cover.h"
#include "esphome/components/number/number.h"
#include "esphome/components/sensor/sensor.h"

namespace esphome {
namespace ergomotion_bed {

// ---- Protocol constants (Keeson MC120PR / MC122SP) -------------------------
static const uint8_t ADDR_BED = 0x07;     // status broadcasts from the control box
static const uint8_t ADDR_REMOTE = 0x01;  // commands from a transmitter (us)

// Command payload = packet bytes 2..6
static const uint8_t MASK_HEAD_UP = 0x01;    // byte 2
static const uint8_t MASK_HEAD_DOWN = 0x02;  // byte 2
static const uint8_t MASK_FOOT_UP = 0x04;    // byte 2
static const uint8_t MASK_FOOT_DOWN = 0x08;  // byte 2
static const uint8_t MASK_ZERO_G = 0x10;     // byte 3
static const uint8_t MASK_FLAT = 0x08;       // byte 5

static const uint8_t FLAG_AUTONOMOUS = 0x04;  // status byte 11

// Frame: [len][src][payload: len bytes][crc]
static const size_t MAX_FRAME_PAYLOAD = 48;                // sanity limit for resync
static const size_t MAX_FRAME_LEN = MAX_FRAME_PAYLOAD + 3;
// Holds at most one partial frame plus a fresh read; process_buffer_() drains it.
static const size_t RX_BUF_SIZE = 2 * MAX_FRAME_LEN;

using Payload = std::array<uint8_t, 5>;

enum class Motor : uint8_t { HEAD = 0, FOOT = 1 };
enum class ButtonType : uint8_t { ZERO_G, FLAT, STOP };
enum class Preset : uint8_t { NONE, ZERO_G, FLAT };

class ErgomotionCover;
class ErgomotionRaiseNumber;

class ErgomotionBed : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  void set_pin(InternalGPIOPin *pin) { this->pin_ = pin; }
  void set_tx_delay(uint32_t ms) { this->tx_delay_ms_ = ms; }
  void set_stop_duration(uint32_t ms) { this->stop_duration_ms_ = ms; }
  void set_preset_start_timeout(uint32_t ms) { this->preset_start_timeout_ms_ = ms; }

  void set_head_position_sensor(sensor::Sensor *s) { this->head_position_sensor_ = s; }
  void set_foot_position_sensor(sensor::Sensor *s) { this->foot_position_sensor_ = s; }
  void set_head_load_sensor(sensor::Sensor *s) { this->head_load_sensor_ = s; }
  void set_foot_load_sensor(sensor::Sensor *s) { this->foot_load_sensor_ = s; }
  void set_preset_moving_binary_sensor(binary_sensor::BinarySensor *s) { this->preset_moving_sensor_ = s; }
  void set_connected_binary_sensor(binary_sensor::BinarySensor *s) { this->connected_sensor_ = s; }
  void register_cover(ErgomotionCover *c) { this->covers_.push_back(c); }

  // ---- Public API (usable from lambdas) ----
  /// Cancel everything and send "full stop" frames.
  void stop();
  /// Start a preset; it is sent until the bed reports autonomous movement.
  void start_preset(Preset preset);
  /// Repeatedly send an arbitrary 5-byte payload (packet bytes 2..6) for
  /// `duration_ms`. Handy for discovering undocumented functions
  /// (massage, light, memory...): id(bed).send_raw({0x00, 0x00, 0x00, 0x00, 0x01}, 1000);
  void send_raw(const Payload &payload, uint32_t duration_ms);

  // ---- Used by covers ----
  void cancel_preset() { this->preset_ = Preset::NONE; }
  void request_trailing_stop();

  bool is_connected() const { return this->connected_; }

 protected:
  void read_bus_(uint32_t now);
  void process_buffer_();
  void handle_frame_(const uint8_t *frame, size_t len);
  void handle_status_(const uint8_t *f, size_t len);
  bool build_payload_(uint32_t now, Payload &out);
  void transmit_(const Payload &payload);
  void cancel_covers_();

  InternalGPIOPin *pin_{nullptr};
  uint32_t tx_delay_ms_{5};
  uint32_t stop_duration_ms_{600};
  uint32_t preset_start_timeout_ms_{3000};

  sensor::Sensor *head_position_sensor_{nullptr};
  sensor::Sensor *foot_position_sensor_{nullptr};
  sensor::Sensor *head_load_sensor_{nullptr};
  sensor::Sensor *foot_load_sensor_{nullptr};
  binary_sensor::BinarySensor *preset_moving_sensor_{nullptr};
  binary_sensor::BinarySensor *connected_sensor_{nullptr};
  std::vector<ErgomotionCover *> covers_;

  bool uart_ok_{false};
  uint8_t rx_buf_[RX_BUF_SIZE]{};  // fixed: no heap use in loop()
  size_t rx_len_{0};
  uint32_t last_rx_ms_{0};          // last time bytes arrived on the bus
  uint32_t last_bed_frame_ms_{0};   // last valid status frame from the bed
  uint32_t last_tx_ms_{0};
  bool tx_slot_open_{false};        // a bed frame finished; one command may be injected
  bool connected_{false};

  // Command state
  Preset preset_{Preset::NONE};
  uint32_t preset_start_ms_{0};
  Payload raw_payload_{};
  uint32_t raw_until_ms_{0};
  bool raw_active_{false};
  uint32_t stop_until_ms_{0};
  bool stop_active_{false};

  // Diagnostics
  uint32_t tx_count_{0};
  uint32_t echo_count_{0};
  uint32_t echo_mismatch_count_{0};
  uint32_t bad_frame_count_{0};
  bool echo_warned_{false};
  uint8_t last_tx_[8]{};
  bool awaiting_echo_{false};
  uint8_t last_status_[MAX_FRAME_LEN]{};  // previous status frame, for change logging
  size_t last_status_len_{0};

  // Last published values (to avoid flooding Home Assistant at ~7 Hz)
  int32_t last_head_pos_{-1}, last_foot_pos_{-1}, last_head_load_{-1}, last_foot_load_{-1};

  HighFrequencyLoopRequester high_freq_;
};

class ErgomotionCover : public cover::Cover, public Parented<ErgomotionBed> {
 public:
  void set_motor(Motor m) { this->motor_ = m; }
  void set_min_position(uint16_t v) { this->min_pos_ = v; }
  void set_max_position(uint16_t v) {
    this->max_pos_ = v;
    this->has_max_ = true;
  }
  void set_travel_timeout(uint32_t ms) { this->travel_timeout_ms_ = ms; }
  void set_stall_timeout(uint32_t ms) { this->stall_timeout_ms_ = ms; }
  void set_raise_number(ErgomotionRaiseNumber *n) { this->raise_number_ = n; }

  cover::CoverTraits get_traits() override;

  // Called by the bed
  void on_status(uint16_t raw_pos, uint8_t remote_mask, uint32_t now);
  uint8_t get_mask(uint32_t now);  // command bits for packet byte 2 (0 = idle)
  void cancel();                   // stop without requesting a trailing stop
  bool is_active() const { return this->dir_ != 0; }
  Motor get_motor() const { return this->motor_; }

 protected:
  void control(const cover::CoverCall &call) override;
  void start_(int8_t dir, bool has_target, uint16_t target);
  void finish_(const char *reason);
  float raw_to_pos_(uint16_t raw) const;
  void publish_(cover::CoverOperation op);

  Motor motor_{Motor::HEAD};
  uint16_t min_pos_{0};
  uint16_t max_pos_{0};
  bool has_max_{false};
  uint32_t travel_timeout_ms_{40000};
  uint32_t stall_timeout_ms_{1500};

  int8_t dir_{0};  // +1 up, -1 down, 0 idle
  bool has_target_{false};
  uint16_t target_{0};
  uint32_t start_ms_{0};
  uint32_t last_change_ms_{0};

  bool have_pos_{false};
  uint16_t raw_pos_{0};

  // Optional 0-100 % slider mirroring this cover. HA draws cover sliders as
  // "amount covered" (full when closed), which reads upside down for a bed.
  ErgomotionRaiseNumber *raise_number_{nullptr};
  int last_raise_pct_{-1};
};

class ErgomotionRaiseNumber : public number::Number {
 public:
  void set_cover(ErgomotionCover *c) { this->cover_ = c; }

 protected:
  void control(float value) override;
  ErgomotionCover *cover_{nullptr};
};

class ErgomotionButton : public button::Button, public Parented<ErgomotionBed> {
 public:
  void set_type(ButtonType t) { this->type_ = t; }

 protected:
  void press_action() override;
  ButtonType type_{ButtonType::STOP};
};

}  // namespace ergomotion_bed
}  // namespace esphome
