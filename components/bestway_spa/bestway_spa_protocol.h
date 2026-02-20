#pragma once

// Pure protocol logic — no platform dependencies.
// Included by bestway_spa.h and host-side tests.
//
// Protocol details from:
// https://github.com/visualapproach/WiFi-remote-for-Bestway-Lay-Z-SPA

#include <cstdint>
#include <cstring>

namespace esphome {
namespace bestway_spa {

// ── Miami 2021 button codes (TYPE1 6-wire) ──────────────────────────
// Wire format is LSB-first; these are the reassembled 16-bit values.
static const uint16_t BTN_NONE    = 0x1B1B;
static const uint16_t BTN_POWER   = 0x0000;
static const uint16_t BTN_LOCK    = 0x0100;
static const uint16_t BTN_TIMER   = 0x0300;
static const uint16_t BTN_BUBBLES = 0x1212;
static const uint16_t BTN_UNIT    = 0x0809;
static const uint16_t BTN_HEAT    = 0x1012;
static const uint16_t BTN_PUMP    = 0x1112;
static const uint16_t BTN_DOWN    = 0x1312;
static const uint16_t BTN_UP      = 0x0200;

// CIO→ESP command bytes
static const uint8_t CIO_CMD1       = 0x01;
static const uint8_t CIO_CMD2_READ  = 0x42;
static const uint8_t CIO_CMD2_WRITE = 0x40;

// ESP→DSP command bytes (different mode byte for the display side)
static const uint8_t DSP_CMD1     = 0x05;
static const uint8_t DSP_CMD2_WRITE = 0x40;
static const uint8_t DSP_CMD2_READ  = 0x42;

// ── 7-segment lookup ────────────────────────────────────────────────
// Wire sends LSB-first bytes with LSB = decimal point (usually set).
// Table stores values with LSB masked off; seg_to_digit() also masks
// its input, so it matches regardless of decimal-point state.
static const uint8_t SEG_BLANK = 0x00;
static const uint8_t SEG_DIGITS[10] = {
    0x7E, 0x0C, 0xB6, 0x9E, 0xCC,  // 0-4
    0xDA, 0xFA, 0x0E, 0xFE, 0xDE,  // 5-9
};
static const uint8_t SEG_E = 0xF2;

// ── Payload layout ──────────────────────────────────────────────────
// 11-byte payload after CMD1+CMD2.  Byte 0 is a control/brightness
// byte (typically 0xC0).  Significant data at odd indices; even
// indices (2,4,6,8) are spacers (typically 0x01).
static const int FRAME_PAYLOAD_LEN = 11;

static const int IDX_CONTROL = 0;    // brightness/control byte
static const int IDX_DIGIT1  = 1;
static const int IDX_DIGIT2  = 3;
static const int IDX_DIGIT3  = 5;
static const int IDX_LED1    = 7;    // heater_red(5), heater_green(6), bubbles(7), lock(3)
static const int IDX_LED2    = 9;    // pump(1), celsius(2), fahrenheit(3), power(4)
// Byte 10: tail byte

// LED bit positions (same for CIO and DSP)
static const uint8_t BIT_HEATER_RED   = (1 << 5);
static const uint8_t BIT_HEATER_GREEN = (1 << 6);
static const uint8_t BIT_BUBBLES      = (1 << 7);
static const uint8_t BIT_LOCK         = (1 << 3);
static const uint8_t BIT_PUMP         = (1 << 1);
static const uint8_t BIT_CELSIUS      = (1 << 2);
static const uint8_t BIT_FAHRENHEIT   = (1 << 3);
static const uint8_t BIT_POWER        = (1 << 4);

// DSP brightness byte: 0x80 | enable | level
static const uint8_t DSP_BRIGHTNESS_DEFAULT = 0x80 | 0x04 | 0x01;

// Default payload for DSP (what to send when no CIO data yet)
static const uint8_t DSP_DEFAULT_PAYLOAD[FRAME_PAYLOAD_LEN] = {
    0xC0, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00
};

// ── Parsed CIO state ───────────────────────────────────────────────
struct SpaState {
  bool valid{false};
  bool power{false};
  bool pump{false};
  bool bubbles{false};
  bool locked{false};
  bool heating{false};       // red LED
  bool heater_standby{false};     // green LED (standby/ready)
  bool celsius{true};
  bool error{false};
  int  error_code{0};
  int  display_temp{0};
};

// ── 7-segment decode ────────────────────────────────────────────────
static int seg_to_digit(uint8_t seg) {
  seg &= 0xFE;
  for (int i = 0; i < 10; i++) {
    if (seg == SEG_DIGITS[i]) return i;
  }
  return -1;
}

static bool seg_is_blank(uint8_t seg) { return (seg & 0xFE) == 0x00; }
static bool seg_is_E(uint8_t seg) { return (seg & 0xFE) == SEG_E; }

// ── Payload parser ──────────────────────────────────────────────────
static SpaState parse_payload(const uint8_t payload[FRAME_PAYLOAD_LEN]) {
  SpaState s;
  uint8_t led1 = payload[IDX_LED1];
  uint8_t led2 = payload[IDX_LED2];

  s.power      = (led2 & BIT_POWER) != 0;
  s.pump       = (led2 & BIT_PUMP) != 0;
  s.celsius    = (led2 & BIT_CELSIUS) != 0;
  s.bubbles    = (led1 & BIT_BUBBLES) != 0;
  s.locked     = (led1 & BIT_LOCK) != 0;
  s.heating    = (led1 & BIT_HEATER_RED) != 0;
  s.heater_standby  = (led1 & BIT_HEATER_GREEN) != 0;

  uint8_t d1 = payload[IDX_DIGIT1];
  uint8_t d2 = payload[IDX_DIGIT2];
  uint8_t d3 = payload[IDX_DIGIT3];

  if (seg_is_E(d1)) {
    s.error = true;
    int tens = seg_to_digit(d2);
    int ones = seg_to_digit(d3);
    if (tens >= 0 && ones >= 0) s.error_code = tens * 10 + ones;
    s.valid = true;
    return s;
  }

  int hundreds = seg_is_blank(d1) ? 0 : seg_to_digit(d1);
  int tens     = seg_to_digit(d2);
  int ones     = seg_to_digit(d3);
  if (tens < 0 || ones < 0 || hundreds < 0) return s;
  int temp = hundreds * 100 + tens * 10 + ones;
  if (temp > 60) return s;

  s.display_temp = temp;
  if ((led2 & BIT_CELSIUS) && (led2 & BIT_FAHRENHEIT)) return s;
  if (!s.power && (s.pump || s.heating || s.bubbles)) return s;

  s.valid = true;
  return s;
}

// ── Error code meanings (from community documentation) ──────────────
// These are common across Bestway models; the actual display shows
// "Exx" where xx is the two-digit code.
static const char *error_code_text(int code) {
  switch (code) {
    case 90: return "No water flow";
    case 94: return "Water temp too low";
    case 95: return "Water temp too high";
    case 96: return "System error";
    case 97: return "Dry fire protection";
    case 99: return "Water temp sensor error";
    default: return nullptr;  // unknown code
  }
}

// ── State comparison ────────────────────────────────────────────────
static bool states_equal(const SpaState &a, const SpaState &b) {
  return a.power == b.power && a.pump == b.pump && a.bubbles == b.bubbles &&
         a.locked == b.locked && a.heating == b.heating && a.heater_standby == b.heater_standby &&
         a.celsius == b.celsius && a.display_temp == b.display_temp &&
         a.error == b.error && a.error_code == b.error_code;
}

// ── Consecutive-match filter ────────────────────────────────────────
struct ConsecutiveMatch {
  SpaState pending{};
  int count{0};

  // Feed a new valid state. Returns true if state is newly confirmed.
  bool feed(const SpaState &s, const SpaState &confirmed, int threshold) {
    if (states_equal(s, pending)) {
      count++;
    } else {
      pending = s;
      count = 1;
    }
    return count >= threshold && !states_equal(s, confirmed);
  }

  void reset() { count = 0; }
};

// ── Button sequence planning ────────────────────────────────────────
struct ButtonStep {
  uint16_t code{BTN_NONE};
  uint16_t hold_ms{0};
};

static const int MAX_BUTTON_STEPS = 3;

struct ButtonSequence {
  ButtonStep steps[MAX_BUTTON_STEPS]{};
  int count{0};
};

// Pure: given a button code and whether spa is locked, produce the
// sequence of button presses needed (unlock → press → re-lock).
static ButtonSequence plan_button_press(uint16_t code, bool locked, uint16_t hold_ms) {
  ButtonSequence seq;
  if (locked && code != BTN_LOCK && code != BTN_POWER) {
    seq.steps[0] = {BTN_LOCK, hold_ms};
    seq.steps[1] = {code, hold_ms};
    seq.steps[2] = {BTN_LOCK, hold_ms};
    seq.count = 3;
  } else {
    seq.steps[0] = {code, hold_ms};
    seq.count = 1;
  }
  return seq;
}

// ── Switch type → state field mapping ───────────────────────────────
enum SwitchType : uint8_t {
  SWITCH_POWER,
  SWITCH_PUMP,
  SWITCH_BUBBLES,
  SWITCH_LOCK,
};

struct SwitchDef {
  SwitchType type;
  uint16_t   button;
  bool SpaState::*field;
};

static const SwitchDef SWITCH_DEFS[] = {
  {SWITCH_POWER,   BTN_POWER,   &SpaState::power},
  {SWITCH_PUMP,    BTN_PUMP,    &SpaState::pump},
  {SWITCH_BUBBLES, BTN_BUBBLES, &SpaState::bubbles},
  {SWITCH_LOCK,    BTN_LOCK,    &SpaState::locked},
};

static const SwitchDef *find_switch_def(SwitchType type) {
  for (const auto &d : SWITCH_DEFS) {
    if (d.type == type) return &d;
  }
  return nullptr;
}

// ── Temperature set planning ────────────────────────────────────────
struct TempSetPlan {
  uint16_t button;   // BTN_UP or BTN_DOWN
  int presses;       // how many times
};

static TempSetPlan plan_temp_set(int current_target, int desired) {
  int delta = desired - current_target;
  return {
    delta > 0 ? BTN_UP : BTN_DOWN,
    delta < 0 ? -delta : delta,
  };
}

// ── Button sequence executor ────────────────────────────────────────
// Steps through a ButtonSequence with timing. No platform deps.
struct ButtonExecutor {
  ButtonSequence seq{};
  int step{0};
  uint32_t step_start{0};
  bool active{false};
  bool holding{false};

  void start(const ButtonSequence &s, uint32_t now) {
    seq = s;
    step = 0;
    step_start = now;
    active = true;
    holding = false;
  }

  // Returns button code to hold, or BTN_NONE. Advances steps on timeout.
  uint16_t tick(uint32_t now) {
    if (!active) return BTN_NONE;
    if (step >= seq.count) { active = false; return BTN_NONE; }

    auto &s = seq.steps[step];
    if (!holding) {
      holding = true;
      step_start = now;
      return s.code;
    }
    if (now - step_start >= s.hold_ms) {
      holding = false;
      step++;
      return BTN_NONE;
    }
    return s.code;
  }
};

}  // namespace bestway_spa
}  // namespace esphome
