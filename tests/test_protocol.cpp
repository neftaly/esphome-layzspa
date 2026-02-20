// Host-side tests for bestway_spa protocol logic.
// Build: g++ -std=c++17 -O2 -Wall -Wextra -o test_protocol test_protocol.cpp && ./test_protocol
// Fuzz:  g++ -std=c++17 -O2 -DFUZZ_ITERATIONS=10000000 -o test_protocol test_protocol.cpp && ./test_protocol

#include "../components/bestway_spa/bestway_spa_protocol.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <ctime>

using namespace esphome::bestway_spa;

static int tests_run = 0;
static int tests_passed = 0;

#define TEST(name) do { tests_run++; printf("  %-60s", name); } while (0)
#define PASS()     do { tests_passed++; printf("PASS\n"); } while (0)

// Test-only helper (not used in production code).
static inline uint8_t reverse_bits(uint8_t b) {
  b = ((b & 0xF0) >> 4) | ((b & 0x0F) << 4);
  b = ((b & 0xCC) >> 2) | ((b & 0x33) << 2);
  b = ((b & 0xAA) >> 1) | ((b & 0x55) << 1);
  return b;
}

// Build a payload with significant bytes at the correct indices.
// Control byte (idx 0) defaults to 0xC0, spacers default to 0x01.
static void make_payload(uint8_t out[FRAME_PAYLOAD_LEN],
                         uint8_t d1, uint8_t d2, uint8_t d3,
                         uint8_t led1, uint8_t led2) {
  // Start with the default DSP payload pattern (control + spacers)
  memcpy(out, DSP_DEFAULT_PAYLOAD, FRAME_PAYLOAD_LEN);
  out[IDX_DIGIT1] = d1;
  out[IDX_DIGIT2] = d2;
  out[IDX_DIGIT3] = d3;
  out[IDX_LED1]   = led1;
  out[IDX_LED2]   = led2;
}

// Parse payload, assert valid, feed 3x to ConsecutiveMatch, update confirmed.
// Use in integration tests when you need to quickly advance to a known state.
static void force_confirm(ConsecutiveMatch &m, SpaState &confirmed,
                          const uint8_t payload[FRAME_PAYLOAD_LEN]) {
  auto s = parse_payload(payload);
  assert(s.valid);
  for (int i = 0; i < 3; i++) m.feed(s, confirmed, 3);
  confirmed = s;
}

// ── Payload layout ──────────────────────────────────────────────────
void test_payload_layout() {
  TEST("payload indices: digits at 1,3,5; LEDs at 7,9");
  assert(IDX_CONTROL == 0);
  assert(IDX_DIGIT1 == 1);
  assert(IDX_DIGIT2 == 3);
  assert(IDX_DIGIT3 == 5);
  assert(IDX_LED1 == 7);
  assert(IDX_LED2 == 9);
  assert(FRAME_PAYLOAD_LEN == 11);
  PASS();

  TEST("payload indices: match visualapproach (DGT1=1, LCK=7, FLT=9)");
  // visualapproach: DGT1_IDX=1, DGT2_IDX=3, DGT3_IDX=5
  // visualapproach: LCK_IDX=7, FLT_IDX=9
  assert(IDX_DIGIT1 == 1 && IDX_DIGIT2 == 3 && IDX_DIGIT3 == 5);
  assert(IDX_LED1 == 7 && IDX_LED2 == 9);
  PASS();

  TEST("DSP default payload matches visualapproach");
  assert(DSP_DEFAULT_PAYLOAD[0] == 0xC0);
  assert(DSP_DEFAULT_PAYLOAD[2] == 0x00);  // spacer
  assert(DSP_DEFAULT_PAYLOAD[10] == 0x00); // tail
  PASS();

  TEST("DSP constants: mode=0x05, write=0x40, read=0x42");
  assert(DSP_CMD1 == 0x05);
  assert(DSP_CMD2_WRITE == 0x40);
  assert(DSP_CMD2_READ == 0x42);
  PASS();
}

// ── 7-segment decode ────────────────────────────────────────────────
void test_seg_decode() {
  TEST("seg_to_digit: all digits 0-9");
  for (int i = 0; i < 10; i++) assert(seg_to_digit(SEG_DIGITS[i]) == i);
  PASS();

  TEST("seg_to_digit: LSB variation ignored (decimal point)");
  for (int i = 0; i < 10; i++) {
    assert(seg_to_digit(SEG_DIGITS[i] | 0x01) == i);
    assert(seg_to_digit(SEG_DIGITS[i] & 0xFE) == i);
  }
  PASS();

  TEST("seg_to_digit: visualapproach values (LSB set) all decode");
  // visualapproach CHARCODES: 0x7F 0x0D 0xB7 0x9F 0xCD 0xDB 0xFB 0x0F 0xFF 0xDF
  uint8_t va_codes[10] = {0x7F, 0x0D, 0xB7, 0x9F, 0xCD, 0xDB, 0xFB, 0x0F, 0xFF, 0xDF};
  for (int i = 0; i < 10; i++) {
    assert(seg_to_digit(va_codes[i]) == i);
  }
  PASS();

  TEST("seg_to_digit: exhaustive — exactly 20 valid byte values");
  {
    int valid_count = 0;
    for (int b = 0; b < 256; b++) {
      int d = seg_to_digit((uint8_t)b);
      if (d >= 0) {
        assert(d >= 0 && d <= 9);
        valid_count++;
      }
    }
    // Each digit has 2 byte values (LSB 0 and LSB 1) → 20 total
    assert(valid_count == 20);
  }
  PASS();

  TEST("seg_to_digit: no two digits share a code");
  for (int i = 0; i < 10; i++) {
    for (int j = i + 1; j < 10; j++) {
      assert(SEG_DIGITS[i] != SEG_DIGITS[j]);
    }
  }
  PASS();

  TEST("seg_is_blank: 0x00/0x01 blank, others not");
  assert(seg_is_blank(0x00));
  assert(seg_is_blank(0x01));
  assert(!seg_is_blank(0x02));
  PASS();

  TEST("seg_is_E: detects E with LSB variation");
  assert(seg_is_E(SEG_E));
  assert(seg_is_E(SEG_E | 0x01));
  assert(!seg_is_E(0x00));
  assert(!seg_is_E(SEG_DIGITS[8]));
  PASS();

  TEST("seg_is_E: E pattern doesn't collide with any digit");
  assert(seg_to_digit(SEG_E) == -1);
  PASS();
}

// ── Bit reversal ────────────────────────────────────────────────────
void test_reverse_bits() {
  TEST("reverse_bits: known values");
  assert(reverse_bits(0x00) == 0x00);
  assert(reverse_bits(0xFF) == 0xFF);
  assert(reverse_bits(0x01) == 0x80);
  assert(reverse_bits(0x80) == 0x01);
  assert(reverse_bits(0x0F) == 0xF0);
  assert(reverse_bits(0xF0) == 0x0F);
  PASS();

  TEST("reverse_bits: double reversal is identity");
  for (int b = 0; b < 256; b++) {
    assert(reverse_bits(reverse_bits((uint8_t)b)) == (uint8_t)b);
  }
  PASS();

  TEST("reverse_bits: single-bit positions");
  for (int i = 0; i < 8; i++) {
    assert(reverse_bits(1 << i) == (1 << (7 - i)));
  }
  PASS();
}

// ── Temperature parsing ─────────────────────────────────────────────
void test_temp_parse() {
  uint8_t p[FRAME_PAYLOAD_LEN];

  TEST("parse: 38C power+celsius");
  make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[8], 0, BIT_POWER | BIT_CELSIUS);
  { auto s = parse_payload(p); assert(s.valid && s.display_temp == 38 && s.power && s.celsius); }
  PASS();

  TEST("parse: 5C (leading zero)");
  make_payload(p, SEG_BLANK, SEG_DIGITS[0], SEG_DIGITS[5], 0, BIT_POWER | BIT_CELSIUS);
  { auto s = parse_payload(p); assert(s.valid && s.display_temp == 5); }
  PASS();

  TEST("parse: 40C (max target)");
  make_payload(p, SEG_BLANK, SEG_DIGITS[4], SEG_DIGITS[0], 0, BIT_POWER | BIT_CELSIUS);
  { auto s = parse_payload(p); assert(s.valid && s.display_temp == 40); }
  PASS();

  TEST("parse: 60 (max valid)");
  make_payload(p, SEG_BLANK, SEG_DIGITS[6], SEG_DIGITS[0], 0, BIT_POWER | BIT_CELSIUS);
  { auto s = parse_payload(p); assert(s.valid && s.display_temp == 60); }
  PASS();

  TEST("parse: 0C");
  make_payload(p, SEG_BLANK, SEG_DIGITS[0], SEG_DIGITS[0], 0, BIT_POWER | BIT_CELSIUS);
  { auto s = parse_payload(p); assert(s.valid && s.display_temp == 0); }
  PASS();

  TEST("parse: rejects temp 61");
  make_payload(p, SEG_BLANK, SEG_DIGITS[6], SEG_DIGITS[1], 0, BIT_POWER | BIT_CELSIUS);
  assert(!parse_payload(p).valid);
  PASS();

  TEST("parse: rejects temp > 60 (100)");
  make_payload(p, SEG_DIGITS[1], SEG_DIGITS[0], SEG_DIGITS[0], 0, BIT_POWER | BIT_CELSIUS);
  assert(!parse_payload(p).valid);
  PASS();

  TEST("parse: all temps 0-60 valid with power+celsius");
  for (int t = 0; t <= 60; t++) {
    int h = t / 100, tens = (t / 10) % 10, ones = t % 10;
    uint8_t d1 = (h == 0) ? SEG_BLANK : SEG_DIGITS[h];
    make_payload(p, d1, SEG_DIGITS[tens], SEG_DIGITS[ones], 0, BIT_POWER | BIT_CELSIUS);
    auto s = parse_payload(p);
    assert(s.valid);
    assert(s.display_temp == t);
  }
  PASS();

  TEST("parse: temp with visualapproach byte values (LSB set)");
  // Simulate what actually comes off the wire: digits with LSB=1
  make_payload(p, 0x01, 0x9F, 0x0F, 0, BIT_POWER | BIT_CELSIUS);
  // 0x01 & 0xFE = 0x00 → blank, 0x9F & 0xFE = 0x9E → digit 3, 0x0F & 0xFE = 0x0E → digit 7
  { auto s = parse_payload(p); assert(s.valid && s.display_temp == 37); }
  PASS();
}

// ── Status LEDs ─────────────────────────────────────────────────────
void test_status_leds() {
  uint8_t p[FRAME_PAYLOAD_LEN];

  TEST("parse: all features on");
  make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[5],
               BIT_HEATER_RED | BIT_HEATER_GREEN | BIT_BUBBLES | BIT_LOCK,
               BIT_PUMP | BIT_CELSIUS | BIT_POWER);
  { auto s = parse_payload(p);
    assert(s.valid && s.power && s.pump && s.bubbles && s.locked && s.heating && s.heater_standby); }
  PASS();

  TEST("parse: power off, everything off");
  make_payload(p, SEG_BLANK, SEG_DIGITS[2], SEG_DIGITS[0], 0, 0);
  { auto s = parse_payload(p); assert(s.valid && !s.power && !s.pump && !s.bubbles && !s.heating); }
  PASS();

  TEST("parse: fahrenheit mode (no celsius)");
  make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[0], 0, BIT_POWER | BIT_FAHRENHEIT);
  { auto s = parse_payload(p); assert(s.valid && !s.celsius); }
  PASS();
}

// ── Error detection ─────────────────────────────────────────────────
void test_errors() {
  uint8_t p[FRAME_PAYLOAD_LEN];

  TEST("parse: error E13");
  make_payload(p, SEG_E, SEG_DIGITS[1], SEG_DIGITS[3], 0, 0);
  { auto s = parse_payload(p); assert(s.valid && s.error && s.error_code == 13); }
  PASS();

  TEST("parse: error E00");
  make_payload(p, SEG_E, SEG_DIGITS[0], SEG_DIGITS[0], 0, 0);
  { auto s = parse_payload(p); assert(s.valid && s.error && s.error_code == 0); }
  PASS();

  TEST("parse: error E99");
  make_payload(p, SEG_E, SEG_DIGITS[9], SEG_DIGITS[9], 0, 0);
  { auto s = parse_payload(p); assert(s.valid && s.error && s.error_code == 99); }
  PASS();

  TEST("parse: error with invalid digit bytes → code 0");
  make_payload(p, SEG_E, 0xA0, 0x50, 0, 0);
  { auto s = parse_payload(p); assert(s.valid && s.error && s.error_code == 0); }
  PASS();

  TEST("parse: error state ignores LED validation");
  make_payload(p, SEG_E, SEG_DIGITS[1], SEG_DIGITS[3],
               BIT_BUBBLES, BIT_PUMP);
  { auto s = parse_payload(p); assert(s.valid && s.error); }
  PASS();

  TEST("parse: error E90 (no water flow)");
  make_payload(p, SEG_E, SEG_DIGITS[9], SEG_DIGITS[0], 0, 0);
  { auto s = parse_payload(p);
    assert(s.valid && s.error && s.error_code == 90); }
  PASS();

  TEST("parse: error E94 (water temp too low)");
  make_payload(p, SEG_E, SEG_DIGITS[9], SEG_DIGITS[4], 0, 0);
  { auto s = parse_payload(p); assert(s.valid && s.error && s.error_code == 94); }
  PASS();

  TEST("parse: error E95 (water temp too high)");
  make_payload(p, SEG_E, SEG_DIGITS[9], SEG_DIGITS[5], 0, 0);
  { auto s = parse_payload(p); assert(s.valid && s.error && s.error_code == 95); }
  PASS();

  TEST("parse: error E96 (system error)");
  make_payload(p, SEG_E, SEG_DIGITS[9], SEG_DIGITS[6], 0, 0);
  { auto s = parse_payload(p); assert(s.valid && s.error && s.error_code == 96); }
  PASS();

  TEST("parse: error E97 (dry fire protection)");
  make_payload(p, SEG_E, SEG_DIGITS[9], SEG_DIGITS[7], 0, 0);
  { auto s = parse_payload(p); assert(s.valid && s.error && s.error_code == 97); }
  PASS();

}

// ── Error code text ─────────────────────────────────────────────────
void test_error_code_text() {
  TEST("error_code_text: known codes");
  assert(error_code_text(90) != nullptr);
  assert(error_code_text(94) != nullptr);
  assert(error_code_text(95) != nullptr);
  assert(error_code_text(96) != nullptr);
  assert(error_code_text(97) != nullptr);
  assert(error_code_text(99) != nullptr);
  PASS();

  TEST("error_code_text: unknown codes return nullptr");
  assert(error_code_text(0) == nullptr);
  assert(error_code_text(1) == nullptr);
  assert(error_code_text(50) == nullptr);
  assert(error_code_text(91) == nullptr);
  assert(error_code_text(98) == nullptr);
  PASS();

  TEST("error_code_text: strings are non-empty");
  int known[] = {90, 94, 95, 96, 97, 99};
  for (int code : known) {
    const char *txt = error_code_text(code);
    assert(txt != nullptr && txt[0] != '\0');
  }
  PASS();
}

// ── Structural validation ───────────────────────────────────────────
void test_validation() {
  uint8_t p[FRAME_PAYLOAD_LEN];

  TEST("parse: rejects C+F both set");
  make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[0], 0, BIT_POWER | BIT_CELSIUS | BIT_FAHRENHEIT);
  assert(!parse_payload(p).valid);
  PASS();

  TEST("parse: rejects pump on when power off");
  make_payload(p, SEG_BLANK, SEG_DIGITS[2], SEG_DIGITS[5], 0, BIT_PUMP | BIT_CELSIUS);
  assert(!parse_payload(p).valid);
  PASS();

  TEST("parse: rejects heating on when power off");
  make_payload(p, SEG_BLANK, SEG_DIGITS[2], SEG_DIGITS[5], BIT_HEATER_RED, BIT_CELSIUS);
  assert(!parse_payload(p).valid);
  PASS();

  TEST("parse: rejects bubbles on when power off");
  make_payload(p, SEG_BLANK, SEG_DIGITS[2], SEG_DIGITS[5], BIT_BUBBLES, BIT_CELSIUS);
  assert(!parse_payload(p).valid);
  PASS();

  TEST("parse: rejects invalid 7-seg in tens position");
  make_payload(p, SEG_BLANK, 0xA0, SEG_DIGITS[5], 0, BIT_POWER | BIT_CELSIUS);
  assert(!parse_payload(p).valid);
  PASS();

  TEST("parse: rejects invalid 7-seg in ones position");
  make_payload(p, SEG_BLANK, SEG_DIGITS[3], 0xA0, 0, BIT_POWER | BIT_CELSIUS);
  assert(!parse_payload(p).valid);
  PASS();

  TEST("parse: rejects invalid 7-seg in hundreds position");
  make_payload(p, 0xA0, SEG_DIGITS[3], SEG_DIGITS[0], 0, BIT_POWER | BIT_CELSIUS);
  assert(!parse_payload(p).valid);
  PASS();
}

// ── states_equal ────────────────────────────────────────────────────
void test_states_equal() {
  TEST("states_equal: identical");
  { SpaState a{}, b{}; a.power = b.power = true; a.display_temp = b.display_temp = 38; assert(states_equal(a, b)); }
  PASS();

  TEST("states_equal: reflexive (parsed state equals itself)");
  {
    uint8_t p[FRAME_PAYLOAD_LEN];
    make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[8],
                 BIT_HEATER_RED | BIT_LOCK, BIT_POWER | BIT_PUMP | BIT_CELSIUS);
    auto s = parse_payload(p);
    assert(s.valid);
    assert(states_equal(s, s));
  }
  PASS();

  TEST("states_equal: differs on each field");
  {
    SpaState base{};
    base.power = true; base.pump = true; base.display_temp = 35;

    SpaState t;
    t = base; t.power = false;       assert(!states_equal(base, t));
    t = base; t.pump = false;        assert(!states_equal(base, t));
    t = base; t.bubbles = true;      assert(!states_equal(base, t));
    t = base; t.locked = true;       assert(!states_equal(base, t));
    t = base; t.heating = true;      assert(!states_equal(base, t));
    t = base; t.heater_standby = true;    assert(!states_equal(base, t));
    t = base; t.celsius = !base.celsius; assert(!states_equal(base, t));
    t = base; t.display_temp = 36;   assert(!states_equal(base, t));
    t = base; t.error = true;        assert(!states_equal(base, t));
    t = base; t.error_code = 1;      assert(!states_equal(base, t));
  }
  PASS();
}

// ── ConsecutiveMatch ────────────────────────────────────────────────
void test_consecutive_match() {
  TEST("ConsecutiveMatch: needs 3 identical to confirm");
  {
    ConsecutiveMatch m;
    SpaState confirmed{};
    SpaState s{}; s.power = true; s.display_temp = 35;
    assert(!m.feed(s, confirmed, 3));
    assert(!m.feed(s, confirmed, 3));
    assert(m.feed(s, confirmed, 3));
  }
  PASS();

  TEST("ConsecutiveMatch: resets on different state");
  {
    ConsecutiveMatch m;
    SpaState c{};
    SpaState a{}; a.display_temp = 30;
    SpaState b{}; b.display_temp = 31;
    m.feed(a, c, 3);
    m.feed(a, c, 3);
    m.feed(b, c, 3);  // reset
    assert(!m.feed(b, c, 3));  // only 2 of b
    assert(m.feed(b, c, 3));   // now 3
  }
  PASS();

  TEST("ConsecutiveMatch: doesn't re-trigger for same confirmed");
  {
    ConsecutiveMatch m;
    SpaState s{}; s.display_temp = 25;
    m.feed(s, s, 3);
    m.feed(s, s, 3);
    assert(!m.feed(s, s, 3));
  }
  PASS();

  TEST("ConsecutiveMatch: threshold=1 confirms immediately");
  {
    ConsecutiveMatch m;
    SpaState c{};
    SpaState s{}; s.power = true;
    assert(m.feed(s, c, 1));
  }
  PASS();

  TEST("ConsecutiveMatch: reset() clears count");
  {
    ConsecutiveMatch m;
    SpaState c{};
    SpaState s{}; s.power = true;
    m.feed(s, c, 3);
    m.feed(s, c, 3);
    m.reset();
    assert(!m.feed(s, c, 3));  // restarted, only 1
    assert(!m.feed(s, c, 3));  // 2
    assert(m.feed(s, c, 3));   // 3
  }
  PASS();
}

// ── Button sequence planning ────────────────────────────────────────
void test_button_planning() {
  TEST("plan_button_press: simple press when unlocked");
  { auto seq = plan_button_press(BTN_PUMP, false, 200);
    assert(seq.count == 1 && seq.steps[0].code == BTN_PUMP && seq.steps[0].hold_ms == 200); }
  PASS();

  TEST("plan_button_press: unlock-press-relock when locked");
  { auto seq = plan_button_press(BTN_PUMP, true, 200);
    assert(seq.count == 3);
    assert(seq.steps[0].code == BTN_LOCK);
    assert(seq.steps[1].code == BTN_PUMP);
    assert(seq.steps[2].code == BTN_LOCK); }
  PASS();

  TEST("plan_button_press: LOCK bypasses auto-unlock");
  assert(plan_button_press(BTN_LOCK, true, 200).count == 1);
  PASS();

  TEST("plan_button_press: POWER bypasses auto-unlock");
  assert(plan_button_press(BTN_POWER, true, 200).count == 1);
  PASS();

  TEST("plan_button_press: all non-exempt codes get 3 steps when locked");
  {
    uint16_t codes[] = {BTN_PUMP, BTN_HEAT, BTN_BUBBLES, BTN_UP, BTN_DOWN, BTN_TIMER, BTN_UNIT};
    for (auto code : codes) {
      auto seq = plan_button_press(code, true, 200);
      assert(seq.count == 3);
      assert(seq.steps[0].code == BTN_LOCK);
      assert(seq.steps[1].code == code);
      assert(seq.steps[2].code == BTN_LOCK);
    }
  }
  PASS();
}

// ── ButtonExecutor ──────────────────────────────────────────────────
void test_button_executor() {
  TEST("ButtonExecutor: single step sequence");
  {
    auto seq = plan_button_press(BTN_PUMP, false, 100);
    ButtonExecutor exec;
    exec.start(seq, 0);
    assert(exec.active);
    assert(exec.tick(0) == BTN_PUMP);    // start holding
    assert(exec.tick(50) == BTN_PUMP);   // still holding
    assert(exec.tick(99) == BTN_PUMP);   // still holding
    assert(exec.tick(100) == BTN_NONE);  // released
    assert(exec.tick(100) == BTN_NONE);  // step past end → deactivated
    assert(!exec.active);
  }
  PASS();

  TEST("ButtonExecutor: 3-step unlock sequence");
  {
    auto seq = plan_button_press(BTN_HEAT, true, 200);
    ButtonExecutor exec;
    exec.start(seq, 1000);

    // Step 0: LOCK
    assert(exec.tick(1000) == BTN_LOCK);
    assert(exec.tick(1100) == BTN_LOCK);
    assert(exec.tick(1200) == BTN_NONE);   // released, step++

    // Step 1: HEAT
    assert(exec.tick(1200) == BTN_HEAT);
    assert(exec.tick(1300) == BTN_HEAT);
    assert(exec.tick(1400) == BTN_NONE);   // released, step++

    // Step 2: re-LOCK
    assert(exec.tick(1400) == BTN_LOCK);
    assert(exec.tick(1500) == BTN_LOCK);
    assert(exec.tick(1600) == BTN_NONE);   // released, step++
    assert(exec.tick(1600) == BTN_NONE);   // past end → deactivated
    assert(!exec.active);
  }
  PASS();

  TEST("ButtonExecutor: not active before start");
  {
    ButtonExecutor exec;
    assert(!exec.active);
    assert(exec.tick(0) == BTN_NONE);
    assert(exec.tick(1000) == BTN_NONE);
  }
  PASS();

  TEST("ButtonExecutor: empty sequence");
  {
    ButtonSequence seq;
    seq.count = 0;
    ButtonExecutor exec;
    exec.start(seq, 0);
    assert(exec.tick(0) == BTN_NONE);
    assert(!exec.active);
  }
  PASS();
}

// ── Switch definitions ──────────────────────────────────────────────
void test_switch_defs() {
  TEST("find_switch_def: all types found");
  assert(find_switch_def(SWITCH_POWER) != nullptr);
  assert(find_switch_def(SWITCH_PUMP) != nullptr);
  assert(find_switch_def(SWITCH_BUBBLES) != nullptr);
  assert(find_switch_def(SWITCH_LOCK) != nullptr);
  PASS();

  TEST("switch_def: pointer-to-member reads correctly");
  {
    SpaState s{}; s.power = true; s.pump = false; s.bubbles = true; s.locked = false;
    assert(s.*(find_switch_def(SWITCH_POWER)->field) == true);
    assert(s.*(find_switch_def(SWITCH_PUMP)->field) == false);
    assert(s.*(find_switch_def(SWITCH_BUBBLES)->field) == true);
    assert(s.*(find_switch_def(SWITCH_LOCK)->field) == false);
  }
  PASS();

  TEST("switch_def: button codes match expected");
  assert(find_switch_def(SWITCH_POWER)->button == BTN_POWER);
  assert(find_switch_def(SWITCH_PUMP)->button == BTN_PUMP);
  assert(find_switch_def(SWITCH_BUBBLES)->button == BTN_BUBBLES);
  assert(find_switch_def(SWITCH_LOCK)->button == BTN_LOCK);
  PASS();
}

// ── Temp set planning ───────────────────────────────────────────────
void test_temp_set_plan() {
  TEST("plan_temp_set: up 5 degrees");
  { auto p = plan_temp_set(30, 35); assert(p.button == BTN_UP && p.presses == 5); }
  PASS();

  TEST("plan_temp_set: down 3 degrees");
  { auto p = plan_temp_set(35, 32); assert(p.button == BTN_DOWN && p.presses == 3); }
  PASS();

  TEST("plan_temp_set: no change → 0 presses");
  { auto p = plan_temp_set(30, 30); assert(p.presses == 0); }
  PASS();

  TEST("plan_temp_set: full range 20→40");
  { auto p = plan_temp_set(20, 40); assert(p.button == BTN_UP && p.presses == 20); }
  PASS();

  TEST("plan_temp_set: full range 40→20");
  { auto p = plan_temp_set(40, 20); assert(p.button == BTN_DOWN && p.presses == 20); }
  PASS();
}

// ── Edge cases ──────────────────────────────────────────────────────
void test_edge_cases() {
  uint8_t p[FRAME_PAYLOAD_LEN];

  TEST("parse: LSB noise on digit bytes");
  make_payload(p, SEG_BLANK | 0x01, SEG_DIGITS[3] | 0x01, SEG_DIGITS[8] | 0x01, 0, BIT_POWER | BIT_CELSIUS);
  { auto s = parse_payload(p); assert(s.valid && s.display_temp == 38); }
  PASS();

  TEST("bit layout: lock/fahrenheit on different bytes");
  make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[0], BIT_LOCK, BIT_POWER | BIT_FAHRENHEIT);
  { auto s = parse_payload(p); assert(s.valid && s.locked && !s.celsius); }
  PASS();

  TEST("parse: all-zero payload → invalid (blank digits at wrong index)");
  { memset(p, 0, FRAME_PAYLOAD_LEN);
    assert(!parse_payload(p).valid); }
  PASS();

  TEST("parse: all-0xFF payload");
  { memset(p, 0xFF, FRAME_PAYLOAD_LEN);
    assert(!parse_payload(p).valid); }
  PASS();

  TEST("parse: control byte doesn't affect result");
  {
    make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[8], 0, BIT_POWER | BIT_CELSIUS);
    auto ref = parse_payload(p);
    assert(ref.valid);

    // Try different control byte values
    for (int val = 0; val < 256; val++) {
      uint8_t q[FRAME_PAYLOAD_LEN];
      memcpy(q, p, FRAME_PAYLOAD_LEN);
      q[IDX_CONTROL] = (uint8_t)val;
      auto s = parse_payload(q);
      assert(s.valid);
      assert(states_equal(s, ref));
    }
  }
  PASS();
}

// ── millis() wraparound ──────────────────────────────────────────────
void test_millis_wraparound() {
  TEST("ButtonExecutor: uint32_t wraparound handles correctly");
  {
    auto seq = plan_button_press(BTN_PUMP, false, 300);
    ButtonExecutor exec;
    uint32_t start = 0xFFFFFF00;
    exec.start(seq, start);

    assert(exec.tick(start) == BTN_PUMP);
    assert(exec.tick(start + 100) == BTN_PUMP);
    assert(exec.tick(start + 200) == BTN_PUMP);
    assert(exec.tick(start + 299) == BTN_PUMP);
    assert(exec.tick(start + 300) == BTN_NONE);  // released (wrapped past 0)
    assert(exec.tick(start + 300) == BTN_NONE);  // past end
    assert(!exec.active);
  }
  PASS();

  TEST("ButtonExecutor: wraparound in 3-step sequence");
  {
    auto seq = plan_button_press(BTN_HEAT, true, 200);
    ButtonExecutor exec;
    uint32_t start = 0xFFFFFF00;
    exec.start(seq, start);

    assert(exec.tick(start) == BTN_LOCK);
    assert(exec.tick(start + 200) == BTN_NONE);

    assert(exec.tick(start + 200) == BTN_HEAT);
    assert(exec.tick(start + 400) == BTN_NONE);

    assert(exec.tick(start + 400) == BTN_LOCK);
    assert(exec.tick(start + 600) == BTN_NONE);
    assert(exec.tick(start + 600) == BTN_NONE);
    assert(!exec.active);
  }
  PASS();
}

// ── Spacer/don't-care byte independence ─────────────────────────────
void test_spacer_independence() {
  TEST("parse: spacer bytes (0,2,4,6,8,10) don't affect result");
  {
    uint8_t ref[FRAME_PAYLOAD_LEN];
    make_payload(ref, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[8],
                 BIT_HEATER_RED | BIT_LOCK, BIT_POWER | BIT_PUMP | BIT_CELSIUS);
    auto ref_state = parse_payload(ref);
    assert(ref_state.valid);

    // All indices NOT used by parse_payload: 0(control), 2, 4, 6, 8, 10
    int spacers[] = {0, 2, 4, 6, 8, 10};
    for (int val = 0; val < 256; val++) {
      for (int si = 0; si < 6; si++) {
        uint8_t p[FRAME_PAYLOAD_LEN];
        memcpy(p, ref, FRAME_PAYLOAD_LEN);
        p[spacers[si]] = (uint8_t)val;
        auto s = parse_payload(p);
        assert(s.valid);
        assert(states_equal(s, ref_state));
      }
    }
  }
  PASS();

  TEST("parse: spacer bytes all 0xFF still valid");
  {
    uint8_t p[FRAME_PAYLOAD_LEN];
    make_payload(p, SEG_BLANK, SEG_DIGITS[2], SEG_DIGITS[5], 0, BIT_POWER | BIT_CELSIUS);
    p[0] = p[2] = p[4] = p[6] = p[8] = p[10] = 0xFF;
    auto s = parse_payload(p);
    assert(s.valid && s.display_temp == 25);
  }
  PASS();
}

// ── Alternating states in ConsecutiveMatch ───────────────────────────
void test_alternating_states() {
  TEST("ConsecutiveMatch: alternating A-B never confirms");
  {
    ConsecutiveMatch m;
    SpaState confirmed{};
    SpaState a{}; a.display_temp = 30;
    SpaState b{}; b.display_temp = 31;

    for (int i = 0; i < 100; i++) {
      SpaState &s = (i % 2 == 0) ? a : b;
      assert(!m.feed(s, confirmed, 3));
    }
  }
  PASS();

  TEST("ConsecutiveMatch: alternating A-B-C never confirms");
  {
    ConsecutiveMatch m;
    SpaState confirmed{};
    SpaState states[3];
    states[0].display_temp = 30;
    states[1].display_temp = 31;
    states[2].display_temp = 32;

    for (int i = 0; i < 99; i++) {
      assert(!m.feed(states[i % 3], confirmed, 3));
    }
  }
  PASS();

  TEST("ConsecutiveMatch: alternating then stable confirms");
  {
    ConsecutiveMatch m;
    SpaState confirmed{};
    SpaState a{}; a.display_temp = 30;
    SpaState b{}; b.display_temp = 31;

    for (int i = 0; i < 10; i++) {
      m.feed((i % 2 == 0) ? a : b, confirmed, 3);
    }
    assert(!m.feed(a, confirmed, 3));  // 1
    assert(!m.feed(a, confirmed, 3));  // 2
    assert(m.feed(a, confirmed, 3));   // 3 → confirmed
  }
  PASS();
}

// ── LSB-first wire simulation ───────────────────────────────────────
// Simulate what the CIO ISR does: assemble bytes LSB-first from a bit stream.
static uint8_t assemble_lsb_first(const uint8_t bits[8]) {
  uint8_t byte = 0;
  for (int i = 0; i < 8; i++) {
    byte = (byte >> 1) | (bits[i] << 7);
  }
  return byte;
}

static uint8_t assemble_msb_first(const uint8_t bits[8]) {
  uint8_t byte = 0;
  for (int i = 0; i < 8; i++) {
    byte = (byte << 1) | bits[i];
  }
  return byte;
}

void test_lsb_first_assembly() {
  TEST("LSB-first assembly: 0x01 from wire");
  {
    // 0x01 = 0000 0001, LSB first on wire: 1,0,0,0,0,0,0,0
    uint8_t bits[8] = {1, 0, 0, 0, 0, 0, 0, 0};
    assert(assemble_lsb_first(bits) == 0x01);
  }
  PASS();

  TEST("LSB-first assembly: 0x80 from wire");
  {
    // 0x80 = 1000 0000, LSB first on wire: 0,0,0,0,0,0,0,1
    uint8_t bits[8] = {0, 0, 0, 0, 0, 0, 0, 1};
    assert(assemble_lsb_first(bits) == 0x80);
  }
  PASS();

  TEST("LSB-first assembly: all seg digits match expected");
  {
    // For each digit, decompose to bits LSB-first, reassemble
    for (int d = 0; d < 10; d++) {
      uint8_t val = SEG_DIGITS[d];
      uint8_t bits[8];
      for (int i = 0; i < 8; i++) bits[i] = (val >> i) & 1;
      assert(assemble_lsb_first(bits) == val);
    }
  }
  PASS();

  TEST("LSB vs MSB: different assembly from same wire bits");
  {
    // Wire sends: 1,0,1,0,0,0,0,0
    uint8_t bits[8] = {1, 0, 1, 0, 0, 0, 0, 0};
    uint8_t lsb = assemble_lsb_first(bits);  // = 0x05
    uint8_t msb = assemble_msb_first(bits);   // = 0xA0
    assert(lsb == 0x05);
    assert(msb == 0xA0);
    assert(lsb != msb);
    // This demonstrates why bit order matters
  }
  PASS();

  TEST("LSB-first: CMD1=0x01 assembled correctly");
  {
    // 0x01 LSB-first: bit 0 = 1, rest = 0
    uint8_t bits[8] = {1, 0, 0, 0, 0, 0, 0, 0};
    assert(assemble_lsb_first(bits) == CIO_CMD1);
  }
  PASS();

  TEST("LSB-first: button code assembly matches expectations");
  {
    // BTN_PUMP = 0x1112, high byte = 0x11, low byte = 0x12
    // ISR sends low byte first (button_bit_idx 0..7), then high byte (8..15)
    // With LSB-first TX: bit 0 of low byte goes first
    uint16_t btn = BTN_PUMP;
    uint8_t lo = btn & 0xFF;         // 0x12
    uint8_t hi = (btn >> 8) & 0xFF;  // 0x11
    // Verify the bytes are what we expect
    assert(lo == 0x12 && hi == 0x11);
  }
  PASS();
}

// ── Fuzz: parse_payload ─────────────────────────────────────────────
#ifndef FUZZ_ITERATIONS
#define FUZZ_ITERATIONS 1000000
#endif

void test_fuzz_parse() {
  TEST("fuzz parse: no crash, invariants hold");
  srand((unsigned)time(nullptr));
  int valid = 0, invalid = 0, errors = 0;
  for (int i = 0; i < FUZZ_ITERATIONS; i++) {
    uint8_t p[FRAME_PAYLOAD_LEN];
    for (int j = 0; j < FRAME_PAYLOAD_LEN; j++) p[j] = rand() & 0xFF;
    auto s = parse_payload(p);

    if (!s.valid) { invalid++; continue; }
    valid++;

    // Invariant: valid state equals itself
    assert(states_equal(s, s));

    if (s.error) { errors++; continue; }

    // Invariant: temp in range
    assert(s.display_temp >= 0 && s.display_temp <= 60);

    // Invariant: power-off → no active features
    if (!s.power) {
      assert(!s.pump);
      assert(!s.heating);
      assert(!s.bubbles);
    }

    // Invariant: C and F not both set
    assert(!(s.celsius && (p[IDX_LED2] & BIT_FAHRENHEIT)));
  }
  printf("PASS (%d valid, %d invalid, %d errors / %d)\n", valid, invalid, errors, FUZZ_ITERATIONS);
  tests_passed++;
}

// ── Fuzz: realistic payloads ────────────────────────────────────────
void test_fuzz_realistic() {
  TEST("fuzz realistic: structured payloads parse at high rate");
  srand((unsigned)time(nullptr));
  int valid = 0, total = FUZZ_ITERATIONS / 10;  // fewer iters, more expensive per
  for (int i = 0; i < total; i++) {
    uint8_t p[FRAME_PAYLOAD_LEN];
    // Start with default pattern
    memcpy(p, DSP_DEFAULT_PAYLOAD, FRAME_PAYLOAD_LEN);

    // Random temp 0-60
    int temp = rand() % 61;
    int h = temp / 100, tens = (temp / 10) % 10, ones = temp % 10;
    p[IDX_DIGIT1] = (h == 0) ? SEG_BLANK : SEG_DIGITS[h];
    p[IDX_DIGIT2] = SEG_DIGITS[tens];
    p[IDX_DIGIT3] = SEG_DIGITS[ones];

    // Random LED state (but valid: power on if features on, not both C+F)
    bool power = rand() & 1;
    p[IDX_LED2] = 0;
    if (power) p[IDX_LED2] |= BIT_POWER;
    if (rand() & 1) p[IDX_LED2] |= BIT_CELSIUS;
    else p[IDX_LED2] |= BIT_FAHRENHEIT;

    p[IDX_LED1] = 0;
    if (power) {
      if (rand() & 1) p[IDX_LED1] |= BIT_PUMP;
      if (rand() & 1) p[IDX_LED1] |= BIT_BUBBLES;
      if (rand() & 1) p[IDX_LED1] |= BIT_HEATER_RED;
      if (rand() & 1) p[IDX_LED1] |= BIT_HEATER_GREEN;
      if (rand() & 1) p[IDX_LED1] |= BIT_LOCK;
    }

    // Add LSB noise (decimal point) randomly
    if (rand() & 1) p[IDX_DIGIT1] |= 0x01;
    if (rand() & 1) p[IDX_DIGIT2] |= 0x01;
    if (rand() & 1) p[IDX_DIGIT3] |= 0x01;

    // Random spacer values
    p[0] = rand() & 0xFF;
    p[2] = rand() & 0xFF;
    p[4] = rand() & 0xFF;
    p[6] = rand() & 0xFF;
    p[8] = rand() & 0xFF;
    p[10] = rand() & 0xFF;

    auto s = parse_payload(p);
    if (s.valid) {
      valid++;
      assert(s.display_temp == temp);
      assert(s.power == power);
    }
  }
  // Structured payloads should parse at a high rate
  double rate = (double)valid / total * 100;
  printf("PASS (%.1f%% valid = %d / %d)\n", rate, valid, total);
  tests_passed++;
  // Should be >90% valid since we construct valid data
  assert(rate > 90.0);
}

// ── Fuzz: ConsecutiveMatch ──────────────────────────────────────────
void test_fuzz_consecutive_match() {
  TEST("fuzz ConsecutiveMatch: never confirms below threshold");
  srand((unsigned)time(nullptr));
  for (int trial = 0; trial < 10000; trial++) {
    ConsecutiveMatch m;
    SpaState confirmed{};
    int threshold = 3;
    SpaState prev{};
    int run = 0;

    for (int i = 0; i < 20; i++) {
      SpaState s{};
      s.display_temp = rand() % 61;
      s.power = rand() & 1;

      bool result = m.feed(s, confirmed, threshold);

      if (states_equal(s, prev)) {
        run++;
      } else {
        run = 1;
        prev = s;
      }

      if (result) {
        assert(run >= threshold);
        assert(!states_equal(s, confirmed));
        confirmed = s;
      }
    }
  }
  PASS();
}

// ── Fuzz: reverse_bits ──────────────────────────────────────────────
void test_fuzz_reverse_bits() {
  TEST("fuzz reverse_bits: exhaustive 256 + properties");
  for (int b = 0; b < 256; b++) {
    uint8_t r = reverse_bits((uint8_t)b);
    // Double reversal = identity
    assert(reverse_bits(r) == (uint8_t)b);
    // Bit count preserved
    int count_b = 0, count_r = 0;
    for (int i = 0; i < 8; i++) {
      if (b & (1 << i)) count_b++;
      if (r & (1 << i)) count_r++;
    }
    assert(count_b == count_r);
  }
  PASS();
}

// ── Fuzz: error codes ───────────────────────────────────────────────
void test_fuzz_error_parsing() {
  TEST("fuzz error: all 2-digit error codes parse correctly");
  {
    uint8_t p[FRAME_PAYLOAD_LEN];
    for (int code = 0; code <= 99; code++) {
      int tens = code / 10, ones = code % 10;
      make_payload(p, SEG_E, SEG_DIGITS[tens], SEG_DIGITS[ones], 0, 0);
      auto s = parse_payload(p);
      assert(s.valid);
      assert(s.error);
      assert(s.error_code == code);
    }
  }
  PASS();

  TEST("fuzz error: known codes have text, parse round-trips");
  {
    int known[] = {90, 94, 95, 96, 97, 99};
    uint8_t p[FRAME_PAYLOAD_LEN];
    for (int code : known) {
      make_payload(p, SEG_E, SEG_DIGITS[code/10], SEG_DIGITS[code%10], 0, 0);
      auto s = parse_payload(p);
      assert(s.valid && s.error && s.error_code == code);
      assert(error_code_text(code) != nullptr);
    }
  }
  PASS();
}

// ── Payload with realistic wire values ──────────────────────────────
void test_wire_realistic_payloads() {
  uint8_t p[FRAME_PAYLOAD_LEN];

  TEST("parse: visualapproach default payload");
  {
    // Default: {0xC0, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x0}
    memcpy(p, DSP_DEFAULT_PAYLOAD, FRAME_PAYLOAD_LEN);
    // digits are 0x01 (blank|dp), 0x01 (blank|dp), 0x01 (blank|dp)
    // LED1 = 0x01, LED2 = 0x01
    // 0x01 & 0xFE = 0x00 → blank for d1
    // But d2=0x01 → blank → seg_to_digit returns -1 → invalid
    auto s = parse_payload(p);
    assert(!s.valid); // default payload is not a valid temp display
  }
  PASS();

  TEST("parse: 38C with dp bits set (as from wire)");
  {
    // Simulate actual wire data (LSB=1 on all bytes)
    memcpy(p, DSP_DEFAULT_PAYLOAD, FRAME_PAYLOAD_LEN);
    p[IDX_DIGIT1] = SEG_BLANK | 0x01;     // blank + dp
    p[IDX_DIGIT2] = SEG_DIGITS[3] | 0x01; // '3' + dp
    p[IDX_DIGIT3] = SEG_DIGITS[8] | 0x01; // '8' + dp
    p[IDX_LED1] = 0;
    p[IDX_LED2] = BIT_POWER | BIT_CELSIUS;
    auto s = parse_payload(p);
    assert(s.valid && s.display_temp == 38 && s.power && s.celsius);
  }
  PASS();

  TEST("parse: heater active + pump + 40C (typical heating state)");
  {
    memcpy(p, DSP_DEFAULT_PAYLOAD, FRAME_PAYLOAD_LEN);
    p[IDX_DIGIT1] = SEG_BLANK;
    p[IDX_DIGIT2] = SEG_DIGITS[4];
    p[IDX_DIGIT3] = SEG_DIGITS[0];
    p[IDX_LED1] = BIT_HEATER_RED | BIT_HEATER_GREEN;
    p[IDX_LED2] = BIT_POWER | BIT_PUMP | BIT_CELSIUS;
    auto s = parse_payload(p);
    assert(s.valid && s.display_temp == 40 && s.heating && s.heater_standby && s.pump);
  }
  PASS();
}

// ── Edge case: ButtonExecutor hold_ms=0 ─────────────────────────────
void test_executor_hold_zero() {
  TEST("ButtonExecutor: hold_ms=0 releases immediately");
  {
    ButtonSequence seq;
    seq.steps[0] = {BTN_PUMP, 0};
    seq.count = 1;
    ButtonExecutor exec;
    exec.start(seq, 1000);

    assert(exec.tick(1000) == BTN_PUMP);   // start holding
    assert(exec.tick(1000) == BTN_NONE);   // 0ms elapsed → released
    assert(exec.tick(1000) == BTN_NONE);   // past end
    assert(!exec.active);
  }
  PASS();

  TEST("ButtonExecutor: hold_ms=0 3-step sequence");
  {
    ButtonSequence seq;
    seq.steps[0] = {BTN_LOCK, 0};
    seq.steps[1] = {BTN_PUMP, 0};
    seq.steps[2] = {BTN_LOCK, 0};
    seq.count = 3;
    ButtonExecutor exec;
    exec.start(seq, 500);

    assert(exec.tick(500) == BTN_LOCK);
    assert(exec.tick(500) == BTN_NONE);   // released
    assert(exec.tick(500) == BTN_PUMP);
    assert(exec.tick(500) == BTN_NONE);
    assert(exec.tick(500) == BTN_LOCK);
    assert(exec.tick(500) == BTN_NONE);
    assert(exec.tick(500) == BTN_NONE);
    assert(!exec.active);
  }
  PASS();

  TEST("ButtonExecutor: hold_ms=UINT16_MAX");
  {
    ButtonSequence seq;
    seq.steps[0] = {BTN_PUMP, 0xFFFF};
    seq.count = 1;
    ButtonExecutor exec;
    exec.start(seq, 0);

    assert(exec.tick(0) == BTN_PUMP);
    assert(exec.tick(30000) == BTN_PUMP);  // 30s, still holding
    assert(exec.tick(65534) == BTN_PUMP);  // just under
    assert(exec.tick(65535) == BTN_NONE);  // released at exactly 65535ms
  }
  PASS();
}

// ── Edge case: ButtonExecutor reuse ─────────────────────────────────
void test_executor_reuse() {
  TEST("ButtonExecutor: complete then start new sequence");
  {
    ButtonExecutor exec;

    // First sequence
    auto seq1 = plan_button_press(BTN_PUMP, false, 100);
    exec.start(seq1, 0);
    assert(exec.tick(0) == BTN_PUMP);
    assert(exec.tick(100) == BTN_NONE);
    assert(exec.tick(100) == BTN_NONE);
    assert(!exec.active);

    // Second sequence on same executor
    auto seq2 = plan_button_press(BTN_HEAT, false, 200);
    exec.start(seq2, 5000);
    assert(exec.active);
    assert(exec.tick(5000) == BTN_HEAT);
    assert(exec.tick(5100) == BTN_HEAT);
    assert(exec.tick(5200) == BTN_NONE);
    assert(exec.tick(5200) == BTN_NONE);
    assert(!exec.active);
  }
  PASS();

  TEST("ButtonExecutor: start new sequence while previous active");
  {
    ButtonExecutor exec;
    auto seq1 = plan_button_press(BTN_PUMP, false, 1000);
    exec.start(seq1, 0);
    assert(exec.tick(0) == BTN_PUMP);
    assert(exec.tick(100) == BTN_PUMP);  // still going

    // Override with new sequence mid-execution
    auto seq2 = plan_button_press(BTN_HEAT, false, 100);
    exec.start(seq2, 200);
    assert(exec.active);
    assert(exec.tick(200) == BTN_HEAT);  // now heat, not pump
    assert(exec.tick(300) == BTN_NONE);
    assert(exec.tick(300) == BTN_NONE);
    assert(!exec.active);
  }
  PASS();
}

// ── Edge case: plan_temp_set extreme values ─────────────────────────
void test_temp_set_extreme() {
  TEST("plan_temp_set: negative current temp");
  { auto p = plan_temp_set(-10, 20); assert(p.button == BTN_UP && p.presses == 30); }
  PASS();

  TEST("plan_temp_set: large values");
  { auto p = plan_temp_set(0, 1000); assert(p.button == BTN_UP && p.presses == 1000); }
  PASS();

  TEST("plan_temp_set: negative desired");
  { auto p = plan_temp_set(20, -5); assert(p.button == BTN_DOWN && p.presses == 25); }
  PASS();

  TEST("plan_temp_set: both negative");
  { auto p = plan_temp_set(-10, -20); assert(p.button == BTN_DOWN && p.presses == 10); }
  PASS();

  TEST("plan_temp_set: single step up");
  { auto p = plan_temp_set(35, 36); assert(p.button == BTN_UP && p.presses == 1); }
  PASS();

  TEST("plan_temp_set: single step down");
  { auto p = plan_temp_set(36, 35); assert(p.button == BTN_DOWN && p.presses == 1); }
  PASS();
}

// ── Edge case: ConsecutiveMatch counter saturation ──────────────────
void test_consecutive_match_saturation() {
  TEST("ConsecutiveMatch: 100K identical feeds don't overflow/break");
  {
    ConsecutiveMatch m;
    SpaState confirmed{};
    SpaState s{}; s.power = true; s.display_temp = 35;

    // First 3 feeds → confirm
    m.feed(s, confirmed, 3);
    m.feed(s, confirmed, 3);
    assert(m.feed(s, confirmed, 3));
    confirmed = s;

    // Feed 100K more of the same — should never re-confirm
    for (int i = 0; i < 100000; i++) {
      assert(!m.feed(s, confirmed, 3));
    }
    // Counter is large but the logic is count >= threshold && !same_as_confirmed
    // Since same_as_confirmed is true, result is always false. Correct.
    assert(m.count > 100000);
  }
  PASS();

  TEST("ConsecutiveMatch: high count then state change still works");
  {
    ConsecutiveMatch m;
    SpaState confirmed{};
    SpaState a{}; a.display_temp = 30;
    SpaState b{}; b.display_temp = 31;

    // Build up high count on a
    for (int i = 0; i < 1000; i++) m.feed(a, confirmed, 3);
    confirmed = a;

    // Switch to b — count resets to 1
    assert(!m.feed(b, confirmed, 3));
    assert(m.count == 1);
    assert(!m.feed(b, confirmed, 3));
    assert(m.count == 2);
    assert(m.feed(b, confirmed, 3));
    assert(m.count == 3);
  }
  PASS();
}

// ── Exhaustive LED bit combinations ─────────────────────────────────
void test_exhaustive_led_combos() {
  TEST("parse: all 65536 LED1xLED2 combos (valid temp, no crash)");
  {
    int valid = 0, invalid = 0;
    for (int led1 = 0; led1 < 256; led1++) {
      for (int led2 = 0; led2 < 256; led2++) {
        uint8_t p[FRAME_PAYLOAD_LEN];
        make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[5],
                     (uint8_t)led1, (uint8_t)led2);
        auto s = parse_payload(p);

        if (!s.valid) { invalid++; continue; }
        valid++;

        // Invariants on valid states
        assert(s.display_temp == 35);
        if (!s.power) {
          assert(!s.pump);
          assert(!s.heating);
          assert(!s.bubbles);
        }
        assert(!(s.celsius && (led2 & BIT_FAHRENHEIT) && (led2 & BIT_CELSIUS)));
      }
    }
    printf("PASS (%d valid, %d invalid / 65536)\n", valid, invalid);
    tests_passed++;
    // Must have some valid and some invalid
    assert(valid > 0 && invalid > 0);
  }
}

// ── Smoke tests: constant self-consistency ──────────────────────────
void test_smoke_constants() {
  TEST("smoke: payload indices all within FRAME_PAYLOAD_LEN");
  assert(IDX_CONTROL >= 0 && IDX_CONTROL < FRAME_PAYLOAD_LEN);
  assert(IDX_DIGIT1 >= 0 && IDX_DIGIT1 < FRAME_PAYLOAD_LEN);
  assert(IDX_DIGIT2 >= 0 && IDX_DIGIT2 < FRAME_PAYLOAD_LEN);
  assert(IDX_DIGIT3 >= 0 && IDX_DIGIT3 < FRAME_PAYLOAD_LEN);
  assert(IDX_LED1 >= 0 && IDX_LED1 < FRAME_PAYLOAD_LEN);
  assert(IDX_LED2 >= 0 && IDX_LED2 < FRAME_PAYLOAD_LEN);
  PASS();

  TEST("smoke: significant indices are all distinct");
  {
    int idxs[] = {IDX_DIGIT1, IDX_DIGIT2, IDX_DIGIT3, IDX_LED1, IDX_LED2};
    for (int i = 0; i < 5; i++)
      for (int j = i+1; j < 5; j++)
        assert(idxs[i] != idxs[j]);
  }
  PASS();

  TEST("smoke: LED bit positions don't overlap within same byte");
  {
    // LED1 bits: HEATER_RED(5), HEATER_GREEN(6), BUBBLES(7), LOCK(3)
    uint8_t led1_mask = BIT_HEATER_RED | BIT_HEATER_GREEN | BIT_BUBBLES | BIT_LOCK;
    // Verify no overlapping bits (sum of individual = OR of all)
    int sum1 = BIT_HEATER_RED + BIT_HEATER_GREEN + BIT_BUBBLES + BIT_LOCK;
    assert(sum1 == led1_mask);

    // LED2 bits: PUMP(1), CELSIUS(2), FAHRENHEIT(3), POWER(4)
    // NOTE: FAHRENHEIT and LOCK share bit 3 but are on different bytes
    uint8_t led2_mask = BIT_PUMP | BIT_CELSIUS | BIT_FAHRENHEIT | BIT_POWER;
    int sum2 = BIT_PUMP + BIT_CELSIUS + BIT_FAHRENHEIT + BIT_POWER;
    assert(sum2 == led2_mask);
  }
  PASS();

  TEST("smoke: CIO and DSP command bytes are distinct");
  assert(CIO_CMD1 != CIO_CMD2_READ);
  assert(CIO_CMD1 != CIO_CMD2_WRITE);
  assert(CIO_CMD2_READ != CIO_CMD2_WRITE);
  assert(DSP_CMD1 != DSP_CMD2_WRITE);
  assert(DSP_CMD1 != DSP_CMD2_READ);
  PASS();

  TEST("smoke: switch defs have unique types and buttons");
  {
    int n = sizeof(SWITCH_DEFS) / sizeof(SWITCH_DEFS[0]);
    for (int i = 0; i < n; i++) {
      for (int j = i+1; j < n; j++) {
        assert(SWITCH_DEFS[i].type != SWITCH_DEFS[j].type);
        assert(SWITCH_DEFS[i].button != SWITCH_DEFS[j].button);
      }
    }
  }
  PASS();

  TEST("smoke: default payload length matches FRAME_PAYLOAD_LEN");
  assert(sizeof(DSP_DEFAULT_PAYLOAD) == FRAME_PAYLOAD_LEN);
  PASS();

  TEST("smoke: BTN_NONE is not a valid command byte");
  assert((BTN_NONE & 0xFF) != CIO_CMD1);
  assert((BTN_NONE >> 8) != CIO_CMD1);
  PASS();

  TEST("smoke: button codes all distinct");
  {
    uint16_t codes[] = {BTN_NONE, BTN_POWER, BTN_LOCK, BTN_TIMER, BTN_BUBBLES,
                        BTN_UNIT, BTN_HEAT, BTN_PUMP, BTN_DOWN, BTN_UP};
    int n = sizeof(codes) / sizeof(codes[0]);
    for (int i = 0; i < n; i++)
      for (int j = i+1; j < n; j++)
        assert(codes[i] != codes[j]);
  }
  PASS();
}

// ── Integration: full session simulation ────────────────────────────
// Simulates a realistic session through the functional core:
// boot → read state → HA toggle pump → button execute → state change
// → HA set temp → discover/plan/execute → error arrives
void test_integration_session() {
  TEST("integration: boot → confirm initial state");
  ConsecutiveMatch match;
  SpaState confirmed{};
  uint8_t p[FRAME_PAYLOAD_LEN];

  // CIO sends 38C, power on, celsius, pump off
  make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[8],
               0, BIT_POWER | BIT_CELSIUS);
  {
    auto s = parse_payload(p);
    assert(s.valid);
    assert(!match.feed(s, confirmed, 3));  // 1
    assert(!match.feed(s, confirmed, 3));  // 2
    assert(match.feed(s, confirmed, 3));   // 3 → confirmed
    confirmed = s;
  }
  assert(confirmed.power && confirmed.display_temp == 38 && confirmed.celsius);
  assert(!confirmed.pump && !confirmed.heating && !confirmed.bubbles);
  PASS();

  TEST("integration: HA toggle pump → plan + execute");
  {
    // find_switch_def to determine button
    auto *pump_def = find_switch_def(SWITCH_PUMP);
    assert(pump_def != nullptr);
    assert(!(confirmed.*(pump_def->field)));  // pump is off

    // Plan the press (not locked)
    auto seq = plan_button_press(pump_def->button, confirmed.locked, 200);
    assert(seq.count == 1);
    assert(seq.steps[0].code == BTN_PUMP);

    // Execute
    ButtonExecutor exec;
    exec.start(seq, 10000);
    assert(exec.tick(10000) == BTN_PUMP);
    assert(exec.tick(10100) == BTN_PUMP);
    assert(exec.tick(10200) == BTN_NONE);
    assert(exec.tick(10200) == BTN_NONE);
    assert(!exec.active);
  }
  PASS();

  TEST("integration: CIO reports pump on → confirm state change");
  {
    // CIO now sends 38C with pump on
    make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[8],
                 0, BIT_POWER | BIT_CELSIUS | BIT_PUMP);
    auto s = parse_payload(p);
    assert(s.valid);
    assert(!match.feed(s, confirmed, 3));
    assert(!match.feed(s, confirmed, 3));
    assert(match.feed(s, confirmed, 3));
    confirmed = s;
  }
  assert(confirmed.pump);
  PASS();

  TEST("integration: HA toggle pump on locked spa → unlock sequence");
  {
    // Lock the spa state
    make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[8],
                 BIT_LOCK, BIT_POWER | BIT_CELSIUS | BIT_PUMP);
    force_confirm(match, confirmed, p);
    assert(confirmed.locked);

    // Plan bubbles press while locked
    auto seq = plan_button_press(BTN_BUBBLES, confirmed.locked, 200);
    assert(seq.count == 3);
    assert(seq.steps[0].code == BTN_LOCK);
    assert(seq.steps[1].code == BTN_BUBBLES);
    assert(seq.steps[2].code == BTN_LOCK);

    // Execute all 3 steps
    ButtonExecutor exec;
    exec.start(seq, 20000);
    uint32_t t = 20000;
    for (int step = 0; step < 3; step++) {
      uint16_t expected = seq.steps[step].code;
      assert(exec.tick(t) == expected);
      t += 200;
      assert(exec.tick(t) == BTN_NONE);
    }
    assert(exec.tick(t) == BTN_NONE);
    assert(!exec.active);
  }
  PASS();

  TEST("integration: HA set temp 38→40 → plan presses");
  {
    // Discover: press UP once to trigger target display
    // After 500ms, read the displayed target (say it shows 38)
    int current_target = 38;
    int desired = 40;
    auto plan = plan_temp_set(current_target, desired);
    assert(plan.button == BTN_UP);
    assert(plan.presses == 2);

    // Execute 2 UP presses
    ButtonExecutor exec;
    for (int i = 0; i < plan.presses; i++) {
      auto seq = plan_button_press(plan.button, false, 200);
      exec.start(seq, 30000 + i * 400);
      uint32_t t = 30000 + i * 400;
      assert(exec.tick(t) == BTN_UP);
      assert(exec.tick(t + 200) == BTN_NONE);
      assert(exec.tick(t + 200) == BTN_NONE);
      assert(!exec.active);
    }
  }
  PASS();

  TEST("integration: CIO reports temp change to 40");
  {
    make_payload(p, SEG_BLANK, SEG_DIGITS[4], SEG_DIGITS[0],
                 BIT_LOCK, BIT_POWER | BIT_CELSIUS | BIT_PUMP);
    force_confirm(match, confirmed, p);
    assert(confirmed.display_temp == 40);
  }
  PASS();

  TEST("integration: heating starts → confirm");
  {
    make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[8],
                 BIT_HEATER_RED | BIT_HEATER_GREEN | BIT_LOCK,
                 BIT_POWER | BIT_CELSIUS | BIT_PUMP);
    force_confirm(match, confirmed, p);
    assert(confirmed.heating && confirmed.heater_standby);
  }
  PASS();

  TEST("integration: error arrives → detected");
  {
    // CIO sends E94 (water temp too low)
    make_payload(p, SEG_E, SEG_DIGITS[9], SEG_DIGITS[4], 0, 0);
    force_confirm(match, confirmed, p);
    assert(confirmed.error && confirmed.error_code == 94);
    assert(error_code_text(94) != nullptr);
  }
  PASS();

  TEST("integration: error clears → back to normal");
  {
    make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[5],
                 0, BIT_POWER | BIT_CELSIUS);
    force_confirm(match, confirmed, p);
    assert(!confirmed.error && confirmed.display_temp == 35);
  }
  PASS();

  TEST("integration: noisy frames rejected, state stays stable");
  {
    SpaState before = confirmed;
    // Send 10 random invalid frames
    for (int i = 0; i < 10; i++) {
      uint8_t garbage[FRAME_PAYLOAD_LEN];
      for (int j = 0; j < FRAME_PAYLOAD_LEN; j++) garbage[j] = (i * 37 + j * 13) & 0xFF;
      auto s = parse_payload(garbage);
      if (!s.valid) {
        match.reset();
      } else {
        match.feed(s, confirmed, 3);
      }
    }
    // Confirmed state unchanged through the noise
    assert(states_equal(confirmed, before));

    // Recover with 3 good frames (different state to trigger confirm)
    make_payload(p, SEG_BLANK, SEG_DIGITS[3], SEG_DIGITS[6],
                 0, BIT_POWER | BIT_CELSIUS);
    auto s = parse_payload(p);
    assert(s.valid && s.display_temp == 36);
    match.feed(s, confirmed, 3);
    match.feed(s, confirmed, 3);
    assert(match.feed(s, confirmed, 3));
    confirmed = s;
    assert(confirmed.display_temp == 36);
  }
  PASS();
}

// ── Integration: panel button collision ─────────────────────────────
void test_integration_panel_collision() {
  TEST("integration: panel activity → same button queue path");
  {
    // Simulate: panel presses BTN_PUMP (physical button)
    // This goes through the same plan_button_press path but with locked=false
    auto seq = plan_button_press(BTN_PUMP, false, 200);
    assert(seq.count == 1);
    assert(seq.steps[0].code == BTN_PUMP);

    // HA also wants to press BTN_HEAT
    // Both go into the same queue; executor handles them sequentially
    auto seq2 = plan_button_press(BTN_HEAT, false, 200);
    assert(seq2.count == 1);

    // Execute first, then second
    ButtonExecutor exec;
    exec.start(seq, 0);
    assert(exec.tick(0) == BTN_PUMP);
    assert(exec.tick(200) == BTN_NONE);
    assert(exec.tick(200) == BTN_NONE);
    assert(!exec.active);

    exec.start(seq2, 300);
    assert(exec.tick(300) == BTN_HEAT);
    assert(exec.tick(500) == BTN_NONE);
    assert(exec.tick(500) == BTN_NONE);
    assert(!exec.active);
  }
  PASS();
}

// ── Main ────────────────────────────────────────────────────────────
int main() {
  printf("=== bestway_spa protocol tests ===\n\n");

  printf("Payload layout:\n");             test_payload_layout();
  printf("\n7-segment decode:\n");          test_seg_decode();
  printf("\nBit reversal:\n");             test_reverse_bits();
  printf("\nTemperature parsing:\n");       test_temp_parse();
  printf("\nStatus LEDs:\n");              test_status_leds();
  printf("\nError detection:\n");          test_errors();
  printf("\nError code text:\n");          test_error_code_text();
  printf("\nStructural validation:\n");    test_validation();
  printf("\nState comparison:\n");         test_states_equal();
  printf("\nConsecutive match:\n");        test_consecutive_match();
  printf("\nButton planning:\n");          test_button_planning();
  printf("\nButton executor:\n");          test_button_executor();
  printf("\nSwitch definitions:\n");       test_switch_defs();
  printf("\nTemp set planning:\n");        test_temp_set_plan();
  printf("\nEdge cases:\n");              test_edge_cases();
  printf("\nmillis() wraparound:\n");      test_millis_wraparound();
  printf("\nSpacer byte independence:\n"); test_spacer_independence();
  printf("\nAlternating states:\n");       test_alternating_states();
  printf("\nLSB-first wire assembly:\n");  test_lsb_first_assembly();
  printf("\nWire-realistic payloads:\n");  test_wire_realistic_payloads();
  printf("\nButtonExecutor hold_ms edge:\n"); test_executor_hold_zero();
  printf("\nButtonExecutor reuse:\n");     test_executor_reuse();
  printf("\nTemp set extreme values:\n");  test_temp_set_extreme();
  printf("\nConsecutiveMatch saturation:\n"); test_consecutive_match_saturation();
  printf("\nExhaustive LED combos:\n");    test_exhaustive_led_combos();
  printf("\nSmoke: constants:\n");         test_smoke_constants();
  printf("\nIntegration: session:\n");     test_integration_session();
  printf("\nIntegration: collision:\n");   test_integration_panel_collision();
  printf("\nFuzz parse (%d):\n", FUZZ_ITERATIONS);  test_fuzz_parse();
  printf("\nFuzz realistic payloads:\n");  test_fuzz_realistic();
  printf("\nFuzz ConsecutiveMatch:\n");    test_fuzz_consecutive_match();
  printf("\nFuzz reverse_bits:\n");        test_fuzz_reverse_bits();
  printf("\nFuzz error parsing:\n");       test_fuzz_error_parsing();

  printf("\n=== %d/%d tests passed ===\n", tests_passed, tests_run);
  return (tests_passed == tests_run) ? 0 : 1;
}
