#pragma once

#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/core/log.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/switch/switch.h"
#include <driver/gpio.h>
#include <esp_intr_alloc.h>
#include <esp_rom_sys.h>
#include <freertos/FreeRTOS.h>
#include "bestway_spa_protocol.h"

namespace esphome {
namespace bestway_spa {

static const char *const TAG = "bestway_spa";

static const int CONSECUTIVE_MATCH = 3;
static const int BUTTON_HOLD_MS    = 200;
static const int BOOT_WAIT_MS      = 1000;
static const int DSP_POLL_MS       = 50;     // ~20Hz
static const int DSP_HALF_CLK_US   = 20;     // 25kHz clock (matches visualapproach)
static const int DSP_CS_GAP_US     = 50;     // gap between CS-framed packets
static const int DSP_BTN_DEBOUNCE_MS = 90;   // panel button debounce window

// ── CIO ISR state (shared with interrupt handlers) ──────────────────
struct CioIsrState {
  volatile uint8_t buf_a[FRAME_PAYLOAD_LEN]{};
  volatile uint8_t buf_b[FRAME_PAYLOAD_LEN]{};
  volatile bool    buf_a_ready{false};
  volatile uint8_t *active_buf{nullptr};
  volatile uint8_t *ready_buf{nullptr};

  volatile uint8_t current_byte{0};
  volatile uint8_t bit_count{0};
  volatile uint8_t byte_count{0};
  volatile uint8_t cmd1{0};
  volatile uint8_t cmd2{0};
  volatile bool    in_frame{false};

  volatile uint16_t button_out{BTN_NONE};
  volatile uint8_t  button_bit_idx{0};
  volatile bool     sending_button{false};
  volatile bool     frame_ready{false};

  gpio_num_t data_pin;
  gpio_num_t clk_pin;
  gpio_num_t cs_pin;
};

// ── CIO ISR handlers ───────────────────────────────────────────────
static void IRAM_ATTR cio_cs_isr(void *arg) {
  auto *s = static_cast<CioIsrState *>(arg);
  if (gpio_get_level(s->cs_pin) == 0) {
    s->bit_count = 0;
    s->byte_count = 0;
    s->current_byte = 0;
    s->cmd1 = 0;
    s->cmd2 = 0;
    s->in_frame = true;
    s->active_buf = s->buf_a_ready ? s->buf_b : s->buf_a;
    s->button_bit_idx = 0;
  } else {
    s->in_frame = false;
    if (s->byte_count == FRAME_PAYLOAD_LEN + 2 && s->cmd1 == CIO_CMD1) {
      s->ready_buf = s->active_buf;
      s->buf_a_ready = (s->active_buf == s->buf_a);
      s->frame_ready = true;
    }
  }
}

static void IRAM_ATTR cio_clk_isr(void *arg) {
  auto *s = static_cast<CioIsrState *>(arg);
  if (!s->in_frame) return;

  if (gpio_get_level(s->clk_pin) == 1) {
    // Rising edge: read data bit (LSB-first)
    int bit = gpio_get_level(s->data_pin);
    s->current_byte = (s->current_byte >> 1) | (bit << 7);
    s->bit_count++;
    if (s->bit_count == 8) {
      if (s->byte_count == 0) {
        s->cmd1 = s->current_byte;
      } else if (s->byte_count == 1) {
        s->cmd2 = s->current_byte;
      } else {
        int idx = s->byte_count - 2;
        if (idx < FRAME_PAYLOAD_LEN)
          const_cast<uint8_t *>(s->active_buf)[idx] = s->current_byte;
      }
      s->byte_count++;
      s->bit_count = 0;
      s->current_byte = 0;
    }
  } else {
    // Falling edge: write button data (LSB-first)
    if (s->cmd2 == CIO_CMD2_READ && s->byte_count >= 2 && s->sending_button) {
      if (s->button_bit_idx < 16) {
        // LSB-first: send bit 0 of byte first, then bit 1, etc.
        // button_out is [high_byte | low_byte], wire order matches.
        gpio_set_level(s->data_pin, (s->button_out >> s->button_bit_idx) & 1);
        s->button_bit_idx++;
      }
    }
  }
}

// ── DSP polled master (bit-bang, LSB-first) ─────────────────────────
struct DspMaster {
  gpio_num_t data_pin;
  gpio_num_t clk_pin;
  gpio_num_t cs_pin;
  uint32_t   last_button_time{0};
  uint16_t   last_button{BTN_NONE};
  bool       panel_active{false};

  void init() {
    gpio_set_direction(data_pin, GPIO_MODE_INPUT_OUTPUT);
    gpio_set_direction(clk_pin, GPIO_MODE_OUTPUT);
    gpio_set_direction(cs_pin, GPIO_MODE_OUTPUT);
    gpio_set_level(clk_pin, 0);
    gpio_set_level(cs_pin, 1);
  }

  void write_byte(uint8_t b) {
    // LSB-first
    for (int i = 0; i < 8; i++) {
      gpio_set_level(data_pin, (b >> i) & 1);
      gpio_set_level(clk_pin, 1);
      esp_rom_delay_us(DSP_HALF_CLK_US);
      gpio_set_level(clk_pin, 0);
      esp_rom_delay_us(DSP_HALF_CLK_US);
    }
  }

  uint8_t read_byte() {
    // LSB-first
    uint8_t b = 0;
    gpio_set_direction(data_pin, GPIO_MODE_INPUT);
    for (int i = 0; i < 8; i++) {
      gpio_set_level(clk_pin, 1);
      esp_rom_delay_us(DSP_HALF_CLK_US);
      b = (b >> 1) | (gpio_get_level(data_pin) << 7);
      gpio_set_level(clk_pin, 0);
      esp_rom_delay_us(DSP_HALF_CLK_US);
    }
    gpio_set_direction(data_pin, GPIO_MODE_OUTPUT);
    return b;
  }

  // Full 4-packet DSP refresh cycle (matches visualapproach protocol):
  //   Packet 1: mode command (0x05)
  //   Packet 2: write command (0x40)
  //   Packet 3: 11-byte payload
  //   Packet 4: brightness byte
  // Then a separate CS transaction to read buttons.
  uint16_t poll(const uint8_t payload[FRAME_PAYLOAD_LEN]) {
    // Packet 1: Mode
    gpio_set_level(cs_pin, 0);
    esp_rom_delay_us(DSP_HALF_CLK_US);
    write_byte(DSP_CMD1);
    gpio_set_level(cs_pin, 1);
    esp_rom_delay_us(DSP_CS_GAP_US);

    // Packet 2: Write command
    gpio_set_level(cs_pin, 0);
    esp_rom_delay_us(DSP_HALF_CLK_US);
    write_byte(DSP_CMD2_WRITE);
    gpio_set_level(cs_pin, 1);
    esp_rom_delay_us(DSP_CS_GAP_US);

    // Packet 3: Payload (11 bytes)
    gpio_set_level(cs_pin, 0);
    esp_rom_delay_us(DSP_HALF_CLK_US);
    for (int i = 0; i < FRAME_PAYLOAD_LEN; i++) write_byte(payload[i]);
    gpio_set_level(cs_pin, 1);
    esp_rom_delay_us(DSP_CS_GAP_US);

    // Packet 4: Brightness
    gpio_set_level(cs_pin, 0);
    esp_rom_delay_us(DSP_HALF_CLK_US);
    write_byte(DSP_BRIGHTNESS_DEFAULT);
    gpio_set_level(cs_pin, 1);
    esp_rom_delay_us(DSP_CS_GAP_US);

    // Read buttons (separate CS transaction)
    gpio_set_level(cs_pin, 0);
    esp_rom_delay_us(DSP_HALF_CLK_US);
    write_byte(DSP_CMD1);
    write_byte(DSP_CMD2_READ);
    uint16_t btn = (read_byte() << 8) | read_byte();
    gpio_set_level(cs_pin, 1);

    // Debounce
    uint32_t now = millis();
    if (btn != BTN_NONE) {
      if (btn == last_button && (now - last_button_time < DSP_BTN_DEBOUNCE_MS)) {
        // Same button within debounce window, suppress
        btn = BTN_NONE;
      } else {
        last_button = btn;
        last_button_time = now;
        panel_active = true;
      }
    } else {
      last_button = BTN_NONE;
      if (panel_active && (now - last_button_time > 500)) {
        panel_active = false;
      }
    }
    return btn;
  }
};

// ── Forward declarations ────────────────────────────────────────────
class BestwaySpaHub;
class BestwaySpaClimate;
class BestwaySpaSwitch;

// ── Hub component ───────────────────────────────────────────────────
class BestwaySpaHub : public PollingComponent {
 public:
  void set_cio_data_pin(InternalGPIOPin *pin) { cio_data_pin_ = pin; }
  void set_cio_clk_pin(InternalGPIOPin *pin)  { cio_clk_pin_ = pin; }
  void set_cio_cs_pin(InternalGPIOPin *pin)   { cio_cs_pin_ = pin; }
  void set_dsp_data_pin(InternalGPIOPin *pin)  { dsp_data_pin_ = pin; }
  void set_dsp_clk_pin(InternalGPIOPin *pin)   { dsp_clk_pin_ = pin; }
  void set_dsp_cs_pin(InternalGPIOPin *pin)    { dsp_cs_pin_ = pin; }

  void set_climate(BestwaySpaClimate *c) { climate_ = c; }
  void register_switch(BestwaySpaSwitch *s) { switches_.push_back(s); }

  float get_setup_priority() const override { return setup_priority::DATA; }

  void setup() override {
    cio_isr_.data_pin = (gpio_num_t) cio_data_pin_->get_pin();
    cio_isr_.clk_pin  = (gpio_num_t) cio_clk_pin_->get_pin();
    cio_isr_.cs_pin   = (gpio_num_t) cio_cs_pin_->get_pin();

    gpio_set_direction(cio_isr_.data_pin, GPIO_MODE_INPUT_OUTPUT);
    gpio_set_direction(cio_isr_.clk_pin, GPIO_MODE_INPUT);
    gpio_set_direction(cio_isr_.cs_pin, GPIO_MODE_INPUT);
    gpio_set_intr_type(cio_isr_.cs_pin, GPIO_INTR_ANYEDGE);
    gpio_set_intr_type(cio_isr_.clk_pin, GPIO_INTR_ANYEDGE);
    gpio_install_isr_service(ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL3);
    gpio_isr_handler_add(cio_isr_.cs_pin, cio_cs_isr, &cio_isr_);
    gpio_isr_handler_add(cio_isr_.clk_pin, cio_clk_isr, &cio_isr_);

    dsp_.data_pin = (gpio_num_t) dsp_data_pin_->get_pin();
    dsp_.clk_pin  = (gpio_num_t) dsp_clk_pin_->get_pin();
    dsp_.cs_pin   = (gpio_num_t) dsp_cs_pin_->get_pin();
    dsp_.init();

    // Initialize DSP payload with defaults
    memcpy(last_payload_, DSP_DEFAULT_PAYLOAD, FRAME_PAYLOAD_LEN);

    boot_time_ = millis();
    ESP_LOGI(TAG, "Setup complete, waiting %dms for boot state", BOOT_WAIT_MS);
  }

  void loop() override;
  void update() override;

  const SpaState &state() const { return confirmed_state_; }
  bool booted() const { return millis() - boot_time_ >= BOOT_WAIT_MS; }

  void queue_button(uint16_t code, bool from_ha) {
    if (from_ha && (!booted() || dsp_.panel_active)) return;
    int next_tail = (seq_tail_ + 1) % SEQ_QUEUE_SIZE;
    if (next_tail == seq_head_) {
      ESP_LOGW(TAG, "Button queue full, dropping 0x%04X", code);
      return;
    }
    ESP_LOGD(TAG, "Button 0x%04X queued (%s%s)", code, from_ha ? "HA" : "panel",
             confirmed_state_.locked ? ", locked" : "");
    auto seq = plan_button_press(code, from_ha && confirmed_state_.locked, BUTTON_HOLD_MS);
    pending_seqs_[seq_tail_] = seq;
    seq_tail_ = next_tail;
  }

  bool temp_suppressed() const { return millis() - temp_suppress_start_ < temp_suppress_ms_; }
  void suppress_temp(uint32_t ms) { temp_suppress_start_ = millis(); temp_suppress_ms_ = ms; }

 private:
  static const int SEQ_QUEUE_SIZE = 8;

  InternalGPIOPin *cio_data_pin_{nullptr};
  InternalGPIOPin *cio_clk_pin_{nullptr};
  InternalGPIOPin *cio_cs_pin_{nullptr};
  InternalGPIOPin *dsp_data_pin_{nullptr};
  InternalGPIOPin *dsp_clk_pin_{nullptr};
  InternalGPIOPin *dsp_cs_pin_{nullptr};

  CioIsrState    cio_isr_{};
  DspMaster      dsp_{};
  ConsecutiveMatch match_{};
  ButtonExecutor btn_exec_{};

  BestwaySpaClimate *climate_{nullptr};
  std::vector<BestwaySpaSwitch *> switches_;

  SpaState confirmed_state_{};
  bool     state_changed_{false};
  uint8_t  last_payload_[FRAME_PAYLOAD_LEN]{};
  uint32_t boot_time_{0};
  uint32_t last_dsp_poll_{0};
  uint32_t temp_suppress_start_{0};
  uint32_t temp_suppress_ms_{0};

  ButtonSequence pending_seqs_[SEQ_QUEUE_SIZE]{};
  int seq_head_{0};
  int seq_tail_{0};

  void update_climate_();
  void update_switches_();
};

// ── Climate entity ──────────────────────────────────────────────────
class BestwaySpaClimate : public climate::Climate, public Parented<BestwaySpaHub> {
 public:
  climate::ClimateTraits traits() override {
    auto t = climate::ClimateTraits();
    t.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
    t.set_visual_min_temperature(20);
    t.set_visual_max_temperature(40);
    t.set_visual_temperature_step(1);
    t.set_supported_modes({climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT});
    return t;
  }

  void control(const climate::ClimateCall &call) override {
    auto *hub = this->parent_;
    if (!hub->booted()) return;

    if (call.get_mode().has_value()) {
      auto mode = *call.get_mode();
      bool heater_active = hub->state().heater_standby || hub->state().heating;
      if ((mode == climate::CLIMATE_MODE_HEAT) != heater_active)
        hub->queue_button(BTN_HEAT, true);
    }

    if (call.get_target_temperature().has_value())
      start_temp_set_(*call.get_target_temperature());
  }

  void update_from_hub() {
    auto &s = this->parent_->state();

    if (!s.power) {
      this->mode = climate::CLIMATE_MODE_OFF;
      this->action = climate::CLIMATE_ACTION_OFF;
    } else if (s.heating) {
      this->mode = climate::CLIMATE_MODE_HEAT;
      this->action = climate::CLIMATE_ACTION_HEATING;
    } else if (s.heater_standby) {
      this->mode = climate::CLIMATE_MODE_HEAT;
      this->action = climate::CLIMATE_ACTION_IDLE;
    } else {
      this->mode = climate::CLIMATE_MODE_OFF;
      this->action = climate::CLIMATE_ACTION_OFF;
    }

    if (!this->parent_->temp_suppressed() && !s.error)
      this->current_temperature = s.display_temp;

    this->publish_state();
  }

  void temp_set_loop(uint32_t now) {
    if (phase_ == IDLE) return;
    auto *hub = this->parent_;

    switch (phase_) {
      case IDLE: break;

      case DISCOVER:
        hub->queue_button(BTN_UP, true);
        hub->suppress_temp(3000);
        phase_start_ = now;
        phase_ = READ_TARGET;
        break;

      case READ_TARGET:
        if (now - phase_start_ < 500) return;
        {
          auto plan = plan_temp_set(hub->state().display_temp, (int) target_);
          if (plan.presses == 0) { phase_ = IDLE; return; }
          temp_btn_ = plan.button;
          remaining_ = plan.presses;
          phase_ = PRESS;
        }
        break;

      case PRESS:
        if (remaining_ <= 0) { phase_start_ = now; phase_ = VERIFY; return; }
        hub->queue_button(temp_btn_, true);
        hub->suppress_temp(3000);
        remaining_--;
        phase_start_ = now;
        phase_ = PRESS_WAIT;
        break;

      case PRESS_WAIT:
        if (now - phase_start_ >= 400) phase_ = PRESS;
        break;

      case VERIFY:
        if (now - phase_start_ < 1000) return;
        if (hub->state().display_temp == (int) target_) {
          this->target_temperature = target_;
          this->publish_state();
        } else {
          ESP_LOGW(TAG, "Temp set verify: wanted %d, got %d", (int) target_, hub->state().display_temp);
        }
        phase_ = IDLE;
        break;
    }
  }

 private:
  enum Phase { IDLE, DISCOVER, READ_TARGET, PRESS, PRESS_WAIT, VERIFY };
  Phase    phase_{IDLE};
  float    target_{0};
  int      remaining_{0};
  uint16_t temp_btn_{BTN_UP};
  uint32_t phase_start_{0};

  void start_temp_set_(float target) {
    if (target < 20 || target > 40) return;
    target_ = target;
    phase_ = DISCOVER;
  }
};

// ── Switch entity ───────────────────────────────────────────────────
class BestwaySpaSwitch : public switch_::Switch, public Parented<BestwaySpaHub> {
 public:
  void set_switch_type(SwitchType type) { type_ = type; }
  SwitchType switch_type() const { return type_; }

  void write_state(bool state) override {
    auto *hub = this->parent_;
    if (!hub->booted()) return;
    auto *def = find_switch_def(type_);
    if (!def) return;
    if ((hub->state().*(def->field)) != state)
      hub->queue_button(def->button, true);
    this->publish_state(state);  // optimistic
  }

  void update_from_hub() {
    auto *def = find_switch_def(type_);
    if (def) this->publish_state(this->parent_->state().*(def->field));
  }

 private:
  SwitchType type_{SWITCH_POWER};
};

// ── Hub method implementations ──────────────────────────────────────
inline void BestwaySpaHub::loop() {
  uint32_t now = millis();

  // DSP poll at ~20Hz
  if (now - last_dsp_poll_ >= DSP_POLL_MS) {
    last_dsp_poll_ = now;
    uint16_t btn = dsp_.poll(last_payload_);
    if (btn != BTN_NONE) queue_button(btn, false);
  }

  // Process CIO frames
  if (cio_isr_.frame_ready) {
    cio_isr_.frame_ready = false;
    uint8_t payload[FRAME_PAYLOAD_LEN];
    memcpy(payload, const_cast<uint8_t *>((uint8_t *) cio_isr_.ready_buf), FRAME_PAYLOAD_LEN);
    memcpy(last_payload_, payload, FRAME_PAYLOAD_LEN);
    ESP_LOGV(TAG, "CIO frame: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
             payload[0], payload[1], payload[2], payload[3], payload[4],
             payload[5], payload[6], payload[7], payload[8], payload[9], payload[10]);

    SpaState s = parse_payload(payload);
    if (!s.valid) { match_.reset(); return; }

    if (match_.feed(s, confirmed_state_, CONSECUTIVE_MATCH)) {
      confirmed_state_ = s;
      state_changed_ = true;
      if (s.error) {
        const char *txt = error_code_text(s.error_code);
        ESP_LOGW(TAG, "Error E%02d: %s", s.error_code, txt ? txt : "unknown");
      } else {
        ESP_LOGD(TAG, "State: %d%s power=%d pump=%d heat=%d/%d bubbles=%d lock=%d",
                 s.display_temp, s.celsius ? "C" : "F", s.power, s.pump,
                 s.heating, s.heater_standby, s.bubbles, s.locked);
      }
    }
  }

  // Step through button sequences
  uint16_t btn_code = btn_exec_.tick(now);
  if (btn_code != BTN_NONE) {
    if (!cio_isr_.sending_button)
      gpio_set_direction(cio_isr_.data_pin, GPIO_MODE_INPUT_OUTPUT);
    cio_isr_.button_out = btn_code;
    cio_isr_.button_bit_idx = 0;
    cio_isr_.sending_button = true;
  } else {
    if (!btn_exec_.active) {
      if (cio_isr_.sending_button)
        gpio_set_direction(cio_isr_.data_pin, GPIO_MODE_INPUT);
      cio_isr_.sending_button = false;
      cio_isr_.button_out = BTN_NONE;
      // Start next queued sequence
      if (seq_head_ != seq_tail_) {
        btn_exec_.start(pending_seqs_[seq_head_], now);
        seq_head_ = (seq_head_ + 1) % SEQ_QUEUE_SIZE;
      }
    }
  }

  if (climate_ != nullptr) climate_->temp_set_loop(now);
}

inline void BestwaySpaHub::update() {
  if (!state_changed_ || !booted()) return;
  state_changed_ = false;
  update_climate_();
  update_switches_();
}

inline void BestwaySpaHub::update_climate_() {
  if (climate_) climate_->update_from_hub();
}

inline void BestwaySpaHub::update_switches_() {
  for (auto *sw : switches_) sw->update_from_hub();
}

}  // namespace bestway_spa
}  // namespace esphome
