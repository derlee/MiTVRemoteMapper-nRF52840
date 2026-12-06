// Native unit tests for the platform-independent core (keymap.h / keymap.cpp / config.h).
// Run:  make -C test        (needs g++; no Arduino toolchain required)
#include <stdio.h>
#include <string.h>

#include "config.h"
#include "keymap.h"

using namespace rc;

static int g_failed = 0, g_checks = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    g_checks++;                                                         \
    if (!(cond)) {                                                      \
      g_failed++;                                                       \
      printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
    }                                                                   \
  } while (0)

#define TEST(name) static void name()
#define RUN(name)               \
  do {                          \
    printf("%s\n", #name);      \
    name();                     \
  } while (0)

// ---------------------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------------------
static size_t feed8(ReportDecoder& d, uint8_t slot, uint8_t k1, uint8_t k2, KeyEvent* ev) {
  uint8_t r[8] = {0, 0, k1, k2, 0, 0, 0, 0};
  return d.feed(slot, r, sizeof(r), ev, 12);
}

static bool next_report(HidOut& o, HidReport* r) {
  if (!o.peek(r)) return false;
  o.pop();
  return true;
}

static bool is_kbd(const HidReport& r, uint8_t mods, uint8_t k1, uint8_t k2 = 0) {
  return r.kind == RPT_KEYBOARD && r.len == 8 && r.data[0] == mods && r.data[1] == 0 &&
         r.data[2] == k1 && r.data[3] == k2 && r.data[4] == 0;
}

static bool is_cons(const HidReport& r, uint16_t usage) {
  return r.kind == RPT_CONSUMER && r.len == 2 && r.data[0] == (usage & 0xFF) &&
         r.data[1] == (usage >> 8);
}

static bool is_sys(const HidReport& r, uint8_t v) {
  return r.kind == RPT_SYSTEM && r.len == 1 && r.data[0] == v;
}

// ---------------------------------------------------------------------------------------
// ReportDecoder
// ---------------------------------------------------------------------------------------
TEST(decoder_maps_the_three_keys_windows_drops) {
  ReportDecoder d;
  KeyEvent ev[12];
  CHECK(feed8(d, 0, 0xF1, 0, ev) == 1 && ev[0].button == BTN_BACK && ev[0].down);
  CHECK(feed8(d, 0, 0, 0, ev) == 1 && ev[0].button == BTN_BACK && !ev[0].down);
  CHECK(feed8(d, 0, 0x80, 0, ev) == 1 && ev[0].button == BTN_VOL_UP && ev[0].down);
  CHECK(feed8(d, 0, 0, 0, ev) == 1 && ev[0].button == BTN_VOL_UP && !ev[0].down);
  CHECK(feed8(d, 0, 0x81, 0, ev) == 1 && ev[0].button == BTN_VOL_DOWN && ev[0].down);
}

TEST(decoder_all_documented_rc003_codes) {
  const struct {
    uint8_t usage;
    Button b;
  } table[] = {{0x66, BTN_POWER}, {0x52, BTN_UP},   {0x51, BTN_DOWN},     {0x50, BTN_LEFT},
               {0x4F, BTN_RIGHT}, {0x28, BTN_OK},   {0xF1, BTN_BACK},     {0x4A, BTN_HOME},
               {0x65, BTN_MENU},  {0x35, BTN_TV},   {0x80, BTN_VOL_UP},   {0x81, BTN_VOL_DOWN},
               {0x3E, BTN_MIC},   {0x24, BTN_HOME}, {0x5D, BTN_MENU},     {0xC0, BTN_TV},
               {0xFF, BTN_POWER}, {0xE9, BTN_VOL_UP}, {0xEA, BTN_VOL_DOWN}};
  for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
    CHECK(button_from_usage(table[i].usage) == table[i].b);
  }
  CHECK(button_from_usage(0x2C) == BTN_NONE);  // space: not a remote key
  CHECK(button_from_usage(0x00) == BTN_NONE);
}

TEST(decoder_key_change_in_one_report_is_up_then_down) {
  ReportDecoder d;
  KeyEvent ev[12];
  feed8(d, 0, 0x52, 0, ev);  // Up down
  const size_t n = feed8(d, 0, 0x51, 0, ev);
  CHECK(n == 2);
  CHECK(ev[0].button == BTN_UP && !ev[0].down);
  CHECK(ev[1].button == BTN_DOWN && ev[1].down);
}

TEST(decoder_two_keys_at_once) {
  ReportDecoder d;
  KeyEvent ev[12];
  CHECK(feed8(d, 0, 0x52, 0x4F, ev) == 2);
  CHECK(ev[0].button == BTN_UP && ev[0].down && ev[1].button == BTN_RIGHT && ev[1].down);
  CHECK(feed8(d, 0, 0x4F, 0, ev) == 1 && ev[0].button == BTN_UP && !ev[0].down);
}

TEST(decoder_ignores_rollover_modifiers_and_bad_lengths) {
  ReportDecoder d;
  KeyEvent ev[12];
  feed8(d, 0, 0x28, 0, ev);                   // OK down
  CHECK(feed8(d, 0, 0x01, 0x01, ev) == 0);    // ErrorRollOver: no change
  uint8_t mods_only[8] = {0x02, 0, 0x28, 0, 0, 0, 0, 0};
  CHECK(d.feed(0, mods_only, 8, ev, 12) == 0);  // modifier byte ignored, OK still held
  uint8_t big[9] = {0};
  CHECK(d.feed(0, big, 9, ev, 12) == 0);
  CHECK(d.feed(0, big, 0, ev, 12) == 0);
  CHECK(d.feed(9, big, 8, ev, 12) == 0);      // bad slot
  CHECK(feed8(d, 0, 0, 0, ev) == 1 && ev[0].button == BTN_OK && !ev[0].down);
}

TEST(decoder_unknown_codes_are_tracked_but_silent) {
  ReportDecoder d;
  KeyEvent ev[12];
  CHECK(feed8(d, 0, 0x2C, 0, ev) == 0);     // unknown down
  CHECK(feed8(d, 0, 0x2C, 0x28, ev) == 1);  // OK added
  CHECK(ev[0].button == BTN_OK && ev[0].down);
  CHECK(feed8(d, 0, 0, 0, ev) == 1);        // unknown up is silent, OK up reported
  CHECK(ev[0].button == BTN_OK && !ev[0].down);
}

TEST(decoder_short_reports) {
  ReportDecoder d;
  KeyEvent ev[12];
  uint8_t two[2] = {0x00, 0x24};
  CHECK(d.feed(1, two, 2, ev, 12) == 1 && ev[0].button == BTN_HOME && ev[0].down);
  uint8_t two0[2] = {0, 0};
  CHECK(d.feed(1, two0, 2, ev, 12) == 1 && ev[0].button == BTN_HOME && !ev[0].down);
  uint8_t one[1] = {0x3E};
  CHECK(d.feed(2, one, 1, ev, 12) == 1 && ev[0].button == BTN_MIC && ev[0].down);
  uint8_t cons[2] = {0xE9, 0x00};  // consumer-style volume in a 2-byte report
  CHECK(d.feed(3, cons, 2, ev, 12) == 1 && ev[0].button == BTN_VOL_UP && ev[0].down);
}

TEST(decoder_slots_are_independent) {
  ReportDecoder d;
  KeyEvent ev[12];
  feed8(d, 0, 0x52, 0, ev);
  CHECK(feed8(d, 1, 0, 0, ev) == 0);         // slot 1 release says nothing about slot 0
  CHECK(feed8(d, 0, 0, 0, ev) == 1 && ev[0].button == BTN_UP && !ev[0].down);
  feed8(d, 0, 0x52, 0, ev);
  d.reset();
  CHECK(feed8(d, 0, 0, 0, ev) == 0);         // after reset nothing is held
}

TEST(decoder_respects_max_out) {
  ReportDecoder d;
  KeyEvent ev[1];
  uint8_t r[8] = {0, 0, 0x52, 0x51, 0x50, 0, 0, 0};
  CHECK(d.feed(0, r, 8, ev, 1) == 1);
}

// ---------------------------------------------------------------------------------------
// HidOut
// ---------------------------------------------------------------------------------------
TEST(hidout_key_press_release) {
  HidOut o;
  HidReport r;
  o.press(KEY(hid::KC_ENTER));
  CHECK(next_report(o, &r) && is_kbd(r, 0, hid::KC_ENTER));
  o.release(KEY(hid::KC_ENTER));
  CHECK(next_report(o, &r) && is_kbd(r, 0, 0));
  CHECK(!o.peek(&r));
}

TEST(hidout_combo_and_overlap) {
  HidOut o;
  HidReport r;
  o.press(KEY(hid::KC_D, hid::MOD_LGUI));
  CHECK(next_report(o, &r) && is_kbd(r, hid::MOD_LGUI, hid::KC_D));
  o.press(KEY(hid::KC_UP));
  CHECK(next_report(o, &r) && is_kbd(r, hid::MOD_LGUI, hid::KC_D, hid::KC_UP));
  o.release(KEY(hid::KC_D, hid::MOD_LGUI));
  CHECK(next_report(o, &r) && is_kbd(r, 0, hid::KC_UP));
  o.release(KEY(hid::KC_UP));
  CHECK(next_report(o, &r) && is_kbd(r, 0, 0));
}

TEST(hidout_refcounts_identical_actions) {
  HidOut o;
  HidReport r;
  o.press(KEY(hid::KC_UP));
  o.press(KEY(hid::KC_UP));
  CHECK(o.queued() == 1);
  next_report(o, &r);
  o.release(KEY(hid::KC_UP));
  CHECK(o.queued() == 0);  // still held by the other reference
  o.release(KEY(hid::KC_UP));
  CHECK(next_report(o, &r) && is_kbd(r, 0, 0));
  o.release(KEY(hid::KC_UP));  // extra release is harmless
  CHECK(o.queued() == 0);
}

TEST(hidout_consumer_stack) {
  HidOut o;
  HidReport r;
  o.press(CONSUMER(hid::CC_VOL_UP));
  CHECK(next_report(o, &r) && is_cons(r, hid::CC_VOL_UP));
  o.press(CONSUMER(hid::CC_AC_BACK));
  CHECK(next_report(o, &r) && is_cons(r, hid::CC_AC_BACK));
  o.release(CONSUMER(hid::CC_AC_BACK));
  CHECK(next_report(o, &r) && is_cons(r, hid::CC_VOL_UP));
  o.release(CONSUMER(hid::CC_VOL_UP));
  CHECK(next_report(o, &r) && is_cons(r, 0));
}

TEST(hidout_system) {
  HidOut o;
  HidReport r;
  o.press(SYSTEM(hid::SYS_SLEEP));
  CHECK(next_report(o, &r) && is_sys(r, 2));
  o.release(SYSTEM(hid::SYS_SLEEP));
  CHECK(next_report(o, &r) && is_sys(r, 0));
}

TEST(hidout_queue_overflow_keeps_newest) {
  HidOut o;
  HidReport r;
  for (int i = 0; i < 40; i++) {
    o.press(CONSUMER(hid::CC_VOL_UP));
    o.release(CONSUMER(hid::CC_VOL_UP));
  }
  CHECK(o.queued() == HidOut::kQueueLen);
  CHECK(o.dropped() == 80 - HidOut::kQueueLen);
  HidReport last;
  while (next_report(o, &r)) last = r;
  CHECK(is_cons(last, 0));  // the final state (released) survives
  o.press(KEY(hid::KC_UP));
  o.clear();
  CHECK(o.queued() == 0);
}

// ---------------------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------------------
static const ButtonConfig kTestMap[BTN_COUNT] = {
    /* Power */ {CONSUMER(hid::CC_MUTE), SYSTEM(hid::SYS_SLEEP), 1500},
    /* Up    */ {KEY(hid::KC_UP), NO_ACTION, 0},
    /* Down  */ {KEY(hid::KC_DOWN), NO_ACTION, 0},
    /* Left  */ {KEY(hid::KC_LEFT), NO_ACTION, 0},
    /* Right */ {KEY(hid::KC_RIGHT), NO_ACTION, 0},
    /* OK    */ {KEY(hid::KC_ENTER), NO_ACTION, 0},
    /* Back  */ {CONSUMER(hid::CC_AC_BACK), KEY(hid::KC_ESC), 600},
    /* Home  */ {NO_ACTION, NO_ACTION, 0},
    /* Menu  */ {NO_ACTION, KEY(hid::KC_F13), 500},
    /* TV    */ {CONSUMER(hid::CC_PLAY_PAUSE), NO_ACTION, 0},
    /* Vol+  */ {CONSUMER(hid::CC_VOL_UP), NO_ACTION, 0},
    /* Vol-  */ {CONSUMER(hid::CC_VOL_DOWN), NO_ACTION, 0},
    /* Mic   */ {KEY(hid::KC_H, hid::MOD_LGUI), NO_ACTION, 0},
};

TEST(engine_mirrors_buttons_without_hold) {
  HidOut o;
  Engine e;
  HidReport r;
  e.begin(kTestMap, &o);
  e.on_button(BTN_UP, true, 100);
  CHECK(next_report(o, &r) && is_kbd(r, 0, hid::KC_UP));
  e.tick(5000);
  CHECK(o.queued() == 0);  // held: no extra reports (Windows does the auto-repeat)
  e.on_button(BTN_UP, false, 5100);
  CHECK(next_report(o, &r) && is_kbd(r, 0, 0));
}

TEST(engine_short_press_emits_tap_pulse) {
  HidOut o;
  Engine e;
  HidReport r;
  e.begin(kTestMap, &o);
  e.on_button(BTN_BACK, true, 1000);
  CHECK(o.queued() == 0);  // undecided until release or hold time
  e.on_button(BTN_BACK, false, 1200);
  CHECK(next_report(o, &r) && is_cons(r, hid::CC_AC_BACK));
  e.tick(1200 + Engine::kTapPulseMs - 1);
  CHECK(o.queued() == 0);
  e.tick(1200 + Engine::kTapPulseMs);
  CHECK(next_report(o, &r) && is_cons(r, 0));
}

TEST(engine_hold_fires_hold_action_only) {
  HidOut o;
  Engine e;
  HidReport r;
  e.begin(kTestMap, &o);
  e.on_button(BTN_POWER, true, 10);
  e.tick(10 + 1499);
  CHECK(o.queued() == 0);
  e.tick(10 + 1500);
  CHECK(next_report(o, &r) && is_sys(r, hid::SYS_SLEEP));
  e.on_button(BTN_POWER, false, 3000);
  CHECK(next_report(o, &r) && is_sys(r, 0));
  e.tick(4000);
  CHECK(o.queued() == 0);  // no tap after a hold
}

TEST(engine_hold_only_button) {
  HidOut o;
  Engine e;
  HidReport r;
  e.begin(kTestMap, &o);
  e.on_button(BTN_MENU, true, 0);
  e.on_button(BTN_MENU, false, 100);  // short press, tap is NO_ACTION
  e.tick(1000);
  CHECK(o.queued() == 0);
  e.on_button(BTN_MENU, true, 2000);
  e.tick(2500);
  CHECK(next_report(o, &r) && is_kbd(r, 0, hid::KC_F13));
}

TEST(engine_ignores_repeats_and_orphan_releases) {
  HidOut o;
  Engine e;
  e.begin(kTestMap, &o);
  e.on_button(BTN_OK, false, 0);  // release without press
  CHECK(o.queued() == 0);
  e.on_button(BTN_OK, true, 1);
  e.on_button(BTN_OK, true, 2);   // duplicate press
  CHECK(o.queued() == 1);
  e.on_button(BTN_HOME, true, 3);  // NO_ACTION button
  e.on_button(BTN_HOME, false, 4);
  CHECK(o.queued() == 1);
  e.on_button((Button)200, true, 5);  // out of range
  CHECK(o.queued() == 1);
}

TEST(engine_release_all_clears_held_and_pending) {
  HidOut o;
  Engine e;
  HidReport r;
  e.begin(kTestMap, &o);
  e.on_button(BTN_VOL_UP, true, 0);
  e.on_button(BTN_BACK, true, 0);
  e.on_button(BTN_BACK, false, 10);  // tap pulse pending
  while (next_report(o, &r)) {
  }
  e.release_all();
  bool cons_zero = false;
  while (next_report(o, &r)) cons_zero = is_cons(r, 0);
  CHECK(cons_zero);
  e.tick(10000);
  CHECK(o.queued() == 0);
  CHECK(!e.is_down(BTN_VOL_UP));
}

TEST(engine_new_press_finishes_pending_tap) {
  HidOut o;
  Engine e;
  HidReport r;
  e.begin(kTestMap, &o);
  e.on_button(BTN_BACK, true, 0);
  e.on_button(BTN_BACK, false, 50);  // tap pressed, release pending
  CHECK(next_report(o, &r) && is_cons(r, hid::CC_AC_BACK));
  e.on_button(BTN_BACK, true, 60);   // pressed again within the pulse
  CHECK(next_report(o, &r) && is_cons(r, 0));
  e.on_button(BTN_BACK, false, 100);
  CHECK(next_report(o, &r) && is_cons(r, hid::CC_AC_BACK));
}

TEST(engine_hold_timer_survives_millis_wraparound) {
  HidOut o;
  Engine e;
  HidReport r;
  e.begin(kTestMap, &o);
  const uint32_t t0 = 0xFFFFFF00u;
  e.on_button(BTN_POWER, true, t0);
  e.tick(t0 + 1000);  // wraps past 0
  CHECK(o.queued() == 0);
  e.tick(t0 + 1500);
  CHECK(next_report(o, &r) && is_sys(r, hid::SYS_SLEEP));
}

// ---------------------------------------------------------------------------------------
// The shipped default map
// ---------------------------------------------------------------------------------------
TEST(default_map_covers_every_button) {
  for (uint8_t b = 0; b < BTN_COUNT; b++) {
    const ButtonConfig& c = cfg::kKeyMap[b];
    CHECK(c.tap.kind != ActKind::None || c.hold.kind != ActKind::None);
  }
  CHECK(cfg::kKeyMap[BTN_BACK].tap == CONSUMER(hid::CC_AC_BACK));
  CHECK(cfg::kKeyMap[BTN_VOL_UP].tap == CONSUMER(hid::CC_VOL_UP));
  CHECK(cfg::kKeyMap[BTN_VOL_DOWN].tap == CONSUMER(hid::CC_VOL_DOWN));
  CHECK(cfg::kKeyMap[BTN_POWER].hold == SYSTEM(hid::SYS_SLEEP));
  CHECK(cfg::kKeyMap[BTN_POWER].hold_ms >= 1000);  // sleep must not be a quick tap
}

TEST(end_to_end_back_key) {
  // BLE report for Back -> decoder -> engine (default map) -> USB report AC Back
  ReportDecoder d;
  HidOut o;
  Engine e;
  HidReport r;
  KeyEvent ev[12];
  e.begin(cfg::kKeyMap, &o);
  size_t n = feed8(d, 0, 0xF1, 0, ev);
  for (size_t i = 0; i < n; i++) e.on_button(ev[i].button, ev[i].down, 0);
  CHECK(next_report(o, &r) && is_cons(r, hid::CC_AC_BACK));
  n = feed8(d, 0, 0, 0, ev);
  for (size_t i = 0; i < n; i++) e.on_button(ev[i].button, ev[i].down, 80);
  CHECK(next_report(o, &r) && is_cons(r, 0));
}

// ---------------------------------------------------------------------------------------
// Key map record (format shared with the web flasher; see web-flasher/test/test_keymap.mjs)
// ---------------------------------------------------------------------------------------
// encode_map(cfg::kKeyMap) as hex. The web flasher's test decodes this same string, so a
// change here means the page and the firmware must change together.
static const char* const kDefaultMapHex =
    "52434b4d010d00000200e20003000200dc0501005200000000000000010051000000000000000100500000"
    "000000000001004f00000000000000010028000000000000000200240200000000000001080700000000"
    "000000010065000000000000000200cd000000000000000200e9000000000000000200ea000000000000"
    "0001080b00000000000000f8af7b9a";

static bool same_map(const ButtonConfig* a, const ButtonConfig* b) {
  for (uint8_t i = 0; i < BTN_COUNT; i++) {
    if (a[i].tap != b[i].tap || a[i].hold != b[i].hold || a[i].hold_ms != b[i].hold_ms) return false;
  }
  return true;
}

// Re-seal a record after editing it, so the test reaches the check it is aimed at.
static void reseal(uint8_t* rec) {
  const uint32_t c = crc32(rec, kMapRecordSize - 4);
  for (int i = 0; i < 4; i++) rec[kMapRecordSize - 4 + i] = (uint8_t)(c >> (8 * i));
}

TEST(map_crc32_check_value) {
  CHECK(crc32((const uint8_t*)"123456789", 9) == 0xCBF43926u);
  CHECK(crc32(nullptr, 0) == 0);
}

TEST(map_default_rows_are_valid) {
  for (uint8_t b = 0; b < BTN_COUNT; b++) CHECK(validate_button(cfg::kKeyMap[b]) == nullptr);
}

TEST(map_encode_matches_golden_and_round_trips) {
  CHECK(kMapRecordSize == 142);
  uint8_t rec[kMapRecordSize];
  char hex[2 * kMapRecordSize + 1];
  encode_map(cfg::kKeyMap, rec);
  hex_encode(rec, sizeof(rec), hex);
  CHECK(strcmp(hex, kDefaultMapHex) == 0);

  ButtonConfig out[BTN_COUNT];
  Button bad = BTN_POWER;
  CHECK(decode_map(rec, sizeof(rec), out, &bad) == nullptr);
  CHECK(bad == BTN_NONE);
  CHECK(same_map(out, cfg::kKeyMap));

  uint8_t back[kMapRecordSize];
  CHECK(hex_decode(kDefaultMapHex, back, sizeof(back)) == sizeof(back));
  CHECK(memcmp(back, rec, sizeof(rec)) == 0);
}

TEST(map_custom_map_round_trips) {
  ButtonConfig m[BTN_COUNT];
  memcpy(m, cfg::kKeyMap, sizeof(m));
  m[BTN_BACK] = ButtonConfig{CONSUMER(hid::CC_AC_BACK), KEY(hid::KC_ESC), 600};
  m[BTN_TV] = ButtonConfig{KEY(0x73 /* F24 */), NO_ACTION, 0};
  m[BTN_MIC] = ButtonConfig{KEY(hid::KC_COMMA, hid::MOD_RALT), NO_ACTION, 0};
  m[BTN_MENU] = ButtonConfig{KEY(0, hid::MOD_LCTRL | hid::MOD_LSHIFT), NO_ACTION, 0};  // modifiers only
  m[BTN_HOME] = ButtonConfig{NO_ACTION, SYSTEM(hid::SYS_POWER_DOWN), kMaxHoldMs};      // hold only
  m[BTN_OK] = ButtonConfig{NO_ACTION, NO_ACTION, 0};                                   // disabled
  uint8_t rec[kMapRecordSize];
  encode_map(m, rec);
  ButtonConfig out[BTN_COUNT];
  Button bad;
  CHECK(decode_map(rec, sizeof(rec), out, &bad) == nullptr);
  CHECK(same_map(out, m));
}

TEST(map_decode_rejects_bad_records_and_leaves_output_alone) {
  uint8_t good[kMapRecordSize], rec[kMapRecordSize];
  encode_map(cfg::kKeyMap, good);
  ButtonConfig out[BTN_COUNT];
  memset(out, 0x5A, sizeof(out));
  ButtonConfig before[BTN_COUNT];
  memcpy(before, out, sizeof(out));
  Button bad;

  CHECK(decode_map(good, kMapRecordSize - 1, out, &bad) != nullptr);
  CHECK(decode_map(nullptr, kMapRecordSize, out, &bad) != nullptr);

  memcpy(rec, good, sizeof(rec)); rec[0] ^= 1; reseal(rec);
  CHECK(decode_map(rec, sizeof(rec), out, &bad) != nullptr && bad == BTN_NONE);
  memcpy(rec, good, sizeof(rec)); rec[4] = 2; reseal(rec);
  CHECK(decode_map(rec, sizeof(rec), out, &bad) != nullptr);
  memcpy(rec, good, sizeof(rec)); rec[5] = BTN_COUNT + 1; reseal(rec);
  CHECK(decode_map(rec, sizeof(rec), out, &bad) != nullptr);
  memcpy(rec, good, sizeof(rec)); rec[6] = 1; reseal(rec);
  CHECK(decode_map(rec, sizeof(rec), out, &bad) != nullptr);
  memcpy(rec, good, sizeof(rec)); rec[20] ^= 0x10;  // payload changed, CRC not updated
  CHECK(strcmp(decode_map(rec, sizeof(rec), out, &bad), "CRC mismatch") == 0);

  // A bad entry names its button.
  memcpy(rec, good, sizeof(rec));
  rec[8 + BTN_MIC * kMapEntrySize] = 9;  // unknown action kind
  reseal(rec);
  CHECK(decode_map(rec, sizeof(rec), out, &bad) != nullptr && bad == BTN_MIC);

  CHECK(memcmp(out, before, sizeof(out)) == 0);
}

TEST(map_validate_rules) {
  const ButtonConfig ok = {KEY(hid::KC_A), NO_ACTION, 0};
  CHECK(validate_button(ok) == nullptr);
  CHECK(validate_button(ButtonConfig{KEY(0xE7), NO_ACTION, 0}) == nullptr);
  CHECK(validate_button(ButtonConfig{KEY(0xE8), NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{Action{ActKind::Key, 0, 0x104}, NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{KEY(0), NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{KEY(0, hid::MOD_LGUI), NO_ACTION, 0}) == nullptr);
  CHECK(validate_button(ButtonConfig{CONSUMER(0), NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{CONSUMER(0x3FF), NO_ACTION, 0}) == nullptr);
  CHECK(validate_button(ButtonConfig{CONSUMER(0x400), NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{Action{ActKind::Consumer, 1, 0xE9}, NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{SYSTEM(0), NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{SYSTEM(3), NO_ACTION, 0}) == nullptr);
  CHECK(validate_button(ButtonConfig{SYSTEM(4), NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{Action{ActKind::None, 0, 1}, NO_ACTION, 0}) != nullptr);
  CHECK(validate_button(ButtonConfig{Action{(ActKind)4, 0, 1}, NO_ACTION, 0}) != nullptr);
  // hold time
  CHECK(validate_button(ButtonConfig{KEY(hid::KC_A), NO_ACTION, 500}) != nullptr);
  CHECK(validate_button(ButtonConfig{KEY(hid::KC_A), KEY(hid::KC_ESC), kMinHoldMs - 1}) != nullptr);
  CHECK(validate_button(ButtonConfig{KEY(hid::KC_A), KEY(hid::KC_ESC), kMinHoldMs}) == nullptr);
  CHECK(validate_button(ButtonConfig{KEY(hid::KC_A), KEY(hid::KC_ESC), kMaxHoldMs}) == nullptr);
  CHECK(validate_button(ButtonConfig{KEY(hid::KC_A), KEY(hid::KC_ESC), kMaxHoldMs + 1}) != nullptr);
  CHECK(validate_button(ButtonConfig{KEY(hid::KC_A), KEY(0xF0), 600}) != nullptr);
}

TEST(map_hex_helpers) {
  const uint8_t d[3] = {0x00, 0xAB, 0xFF};
  char h[7];
  hex_encode(d, 3, h);
  CHECK(strcmp(h, "00abff") == 0);
  uint8_t o[3] = {1, 1, 1};
  CHECK(hex_decode("00ABff", o, 3) == 3 && memcmp(o, d, 3) == 0);
  CHECK(hex_decode("00abf", o, 3) == 0);    // too short
  CHECK(hex_decode("00abff00", o, 3) == 0); // too long
  CHECK(hex_decode("00abfg", o, 3) == 0);   // not hex
  CHECK(hex_decode("00 bff", o, 3) == 0);
  CHECK(hex_decode(nullptr, o, 3) == 0);
}

TEST(map_decoded_map_drives_the_engine) {
  // Back remapped to tap: Esc, hold 0.6 s: Alt+F4, sent through the record format.
  ButtonConfig m[BTN_COUNT];
  memcpy(m, cfg::kKeyMap, sizeof(m));
  m[BTN_BACK] = ButtonConfig{KEY(hid::KC_ESC), KEY(0x3D /* F4 */, hid::MOD_LALT), 600};
  uint8_t rec[kMapRecordSize];
  encode_map(m, rec);
  ButtonConfig live[BTN_COUNT];
  Button bad;
  CHECK(decode_map(rec, sizeof(rec), live, &bad) == nullptr);

  HidOut o;
  Engine e;
  e.begin(live, &o);
  HidReport r;
  e.on_button(BTN_BACK, true, 0);
  e.on_button(BTN_BACK, false, 100);
  CHECK(next_report(o, &r) && is_kbd(r, 0, hid::KC_ESC));
  e.tick(200);
  CHECK(next_report(o, &r) && is_kbd(r, 0, 0));
  e.on_button(BTN_BACK, true, 1000);
  e.tick(1700);
  CHECK(next_report(o, &r) && is_kbd(r, hid::MOD_LALT, 0x3D));
  e.on_button(BTN_BACK, false, 1800);
  CHECK(next_report(o, &r) && is_kbd(r, 0, 0));
  CHECK(!next_report(o, &r));
}

int main() {
  RUN(decoder_maps_the_three_keys_windows_drops);
  RUN(decoder_all_documented_rc003_codes);
  RUN(decoder_key_change_in_one_report_is_up_then_down);
  RUN(decoder_two_keys_at_once);
  RUN(decoder_ignores_rollover_modifiers_and_bad_lengths);
  RUN(decoder_unknown_codes_are_tracked_but_silent);
  RUN(decoder_short_reports);
  RUN(decoder_slots_are_independent);
  RUN(decoder_respects_max_out);
  RUN(hidout_key_press_release);
  RUN(hidout_combo_and_overlap);
  RUN(hidout_refcounts_identical_actions);
  RUN(hidout_consumer_stack);
  RUN(hidout_system);
  RUN(hidout_queue_overflow_keeps_newest);
  RUN(engine_mirrors_buttons_without_hold);
  RUN(engine_short_press_emits_tap_pulse);
  RUN(engine_hold_fires_hold_action_only);
  RUN(engine_hold_only_button);
  RUN(engine_ignores_repeats_and_orphan_releases);
  RUN(engine_release_all_clears_held_and_pending);
  RUN(engine_new_press_finishes_pending_tap);
  RUN(engine_hold_timer_survives_millis_wraparound);
  RUN(default_map_covers_every_button);
  RUN(end_to_end_back_key);
  RUN(map_crc32_check_value);
  RUN(map_default_rows_are_valid);
  RUN(map_encode_matches_golden_and_round_trips);
  RUN(map_custom_map_round_trips);
  RUN(map_decode_rejects_bad_records_and_leaves_output_alone);
  RUN(map_validate_rules);
  RUN(map_hex_helpers);
  RUN(map_decoded_map_drives_the_engine);
  printf("\n%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
