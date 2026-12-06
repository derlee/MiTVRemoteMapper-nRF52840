// keymap.cpp -- see keymap.h. Pure C++11, no platform dependencies.
#include "keymap.h"

#include <string.h>

namespace rc {

// ---------------------------------------------------------------------------------------
// Buttons
// ---------------------------------------------------------------------------------------
const char* button_name(Button b) {
  switch (b) {
    case BTN_POWER: return "Power";
    case BTN_UP: return "Up";
    case BTN_DOWN: return "Down";
    case BTN_LEFT: return "Left";
    case BTN_RIGHT: return "Right";
    case BTN_OK: return "OK";
    case BTN_BACK: return "Back";
    case BTN_HOME: return "Home";
    case BTN_MENU: return "Menu";
    case BTN_TV: return "TV";
    case BTN_VOL_UP: return "Vol+";
    case BTN_VOL_DOWN: return "Vol-";
    case BTN_MIC: return "Mic";
    default: return "?";
  }
}

Button button_from_usage(uint8_t usage) {
  switch (usage) {
    // Codes documented for RC003 (Keyboard page 0x07)
    case 0x66: return BTN_POWER;
    case 0x52: return BTN_UP;
    case 0x51: return BTN_DOWN;
    case 0x50: return BTN_LEFT;
    case 0x4F: return BTN_RIGHT;
    case 0x28: return BTN_OK;
    case 0xF1: return BTN_BACK;      // Windows' keyboard driver drops this one
    case 0x4A: return BTN_HOME;
    case 0x65: return BTN_MENU;
    case 0x35: return BTN_TV;
    case 0x80: return BTN_VOL_UP;    // dropped by Windows
    case 0x81: return BTN_VOL_DOWN;  // dropped by Windows
    case 0x3E: return BTN_MIC;       // the mic key also arrives as Keyboard F5
    // Alternate codes reported by RemoteMapper-ESP32 for some firmware revisions.
    // None of them collide with a code above, and the remote has no letter/number keys.
    case 0xFF: return BTN_POWER;
    case 0x24: return BTN_HOME;
    case 0x5D: return BTN_MENU;
    case 0xC0: return BTN_TV;
    case 0x04: return BTN_MIC;
    case 0xE9: return BTN_VOL_UP;    // consumer-style volume codes in short reports
    case 0xEA: return BTN_VOL_DOWN;
    default: return BTN_NONE;
  }
}

// ---------------------------------------------------------------------------------------
// Key map record
// ---------------------------------------------------------------------------------------
uint32_t crc32(const uint8_t* data, size_t len) {
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++) {
    c ^= data[i];
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
  }
  return ~c;
}

static const char* validate_action(const Action& a) {
  switch (a.kind) {
    case ActKind::None:
      return (a.mods == 0 && a.code == 0) ? nullptr : "empty action carries data";
    case ActKind::Key:
      if (a.code > 0xE7) return "key code out of range";
      if (a.code == 0 && a.mods == 0) return "key with no code and no modifier";
      return nullptr;
    case ActKind::Consumer:
      return (a.mods == 0 && a.code >= 1 && a.code <= 0x3FF) ? nullptr : "media key out of range";
    case ActKind::System:
      return (a.mods == 0 && a.code >= 1 && a.code <= 3) ? nullptr : "system action out of range";
    default:
      return "unknown action type";
  }
}

const char* validate_button(const ButtonConfig& c) {
  const char* why = validate_action(c.tap);
  if (why) return why;
  why = validate_action(c.hold);
  if (why) return why;
  if (c.hold.kind == ActKind::None) return c.hold_ms == 0 ? nullptr : "hold time without hold action";
  if (c.hold_ms < kMinHoldMs || c.hold_ms > kMaxHoldMs) return "hold time out of range";
  return nullptr;
}

static void put16(uint8_t* p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}
static void put32(uint8_t* p, uint32_t v) {
  put16(p, (uint16_t)v);
  put16(p + 2, (uint16_t)(v >> 16));
}
static uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t* p) { return get16(p) | ((uint32_t)get16(p + 2) << 16); }

static void put_action(uint8_t* p, const Action& a) {
  p[0] = (uint8_t)a.kind;
  p[1] = a.mods;
  put16(p + 2, a.code);
}
static Action get_action(const uint8_t* p) { return Action{(ActKind)p[0], p[1], get16(p + 2)}; }

void encode_map(const ButtonConfig* map, uint8_t out[kMapRecordSize]) {
  memset(out, 0, kMapRecordSize);
  put32(out, kMapMagic);
  out[4] = kMapVersion;
  out[5] = BTN_COUNT;
  for (uint8_t b = 0; b < BTN_COUNT; b++) {
    uint8_t* e = out + 8 + b * kMapEntrySize;
    put_action(e, map[b].tap);
    put_action(e + 4, map[b].hold);
    put16(e + 8, map[b].hold_ms);
  }
  put32(out + kMapRecordSize - 4, crc32(out, kMapRecordSize - 4));
}

const char* decode_map(const uint8_t* rec, size_t len, ButtonConfig* out, Button* bad_button) {
  *bad_button = BTN_NONE;
  if (rec == nullptr || len != kMapRecordSize) return "wrong length";
  if (get32(rec) != kMapMagic) return "not a key map";
  if (rec[4] != kMapVersion) return "unsupported format version";
  if (rec[5] != BTN_COUNT) return "wrong button count";
  if (get16(rec + 6) != 0) return "reserved field not zero";
  if (get32(rec + kMapRecordSize - 4) != crc32(rec, kMapRecordSize - 4)) return "CRC mismatch";

  ButtonConfig tmp[BTN_COUNT];
  for (uint8_t b = 0; b < BTN_COUNT; b++) {
    const uint8_t* e = rec + 8 + b * kMapEntrySize;
    tmp[b].tap = get_action(e);
    tmp[b].hold = get_action(e + 4);
    tmp[b].hold_ms = get16(e + 8);
    const char* why = validate_button(tmp[b]);
    if (why) {
      *bad_button = (Button)b;
      return why;
    }
  }
  memcpy(out, tmp, sizeof(tmp));
  return nullptr;
}

void hex_encode(const uint8_t* data, size_t len, char* out) {
  static const char kDigits[] = "0123456789abcdef";
  for (size_t i = 0; i < len; i++) {
    out[2 * i] = kDigits[data[i] >> 4];
    out[2 * i + 1] = kDigits[data[i] & 15];
  }
  out[2 * len] = 0;
}

static int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

size_t hex_decode(const char* hex, uint8_t* out, size_t max) {
  if (hex == nullptr) return 0;
  const size_t n = strlen(hex);
  if (n != 2 * max) return 0;
  for (size_t i = 0; i < max; i++) {
    const int hi = hex_digit(hex[2 * i]), lo = hex_digit(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return 0;
    out[i] = (uint8_t)((hi << 4) | lo);
  }
  return max;
}

// ---------------------------------------------------------------------------------------
// ReportDecoder
// ---------------------------------------------------------------------------------------
static bool contains(const uint8_t* set, uint8_t n, uint8_t v) {
  for (uint8_t i = 0; i < n; i++) {
    if (set[i] == v) return true;
  }
  return false;
}

void ReportDecoder::reset() {
  memset(prev_, 0, sizeof(prev_));
  memset(prev_n_, 0, sizeof(prev_n_));
}

void ReportDecoder::reset_slot(uint8_t slot) {
  if (slot >= kSlots) return;
  memset(prev_[slot], 0, sizeof(prev_[slot]));
  prev_n_[slot] = 0;
}

size_t ReportDecoder::feed(uint8_t slot, const uint8_t* data, size_t len, KeyEvent* out,
                           size_t max_out) {
  if (slot >= kSlots || data == nullptr || len == 0 || len > 8) return 0;

  uint8_t cur[6];
  uint8_t n = 0;

  if (len == 8) {
    // Standard keyboard input report: [modifiers, reserved, key1..key6]
    for (size_t i = 2; i < 8; i++) {
      const uint8_t u = data[i];
      if (u == 0x00) continue;
      if (u == 0x01) return 0;  // ErrorRollOver: report carries no usable state
      if (!contains(cur, n, u)) cur[n++] = u;
    }
  } else {
    // Short reports seen on some firmware revisions (same heuristic as RemoteMapper-ESP32):
    // the key sits in byte 1 (2-byte reports), byte 2 (3..7-byte reports) or byte 0.
    uint8_t k;
    if (len == 1) {
      k = data[0];
    } else if (len == 2) {
      k = data[1] ? data[1] : data[0];
    } else {
      k = data[2] ? data[2] : data[0];
    }
    if (k) cur[n++] = k;
  }

  size_t w = 0;
  uint8_t* prev = prev_[slot];
  const uint8_t pn = prev_n_[slot];

  // Releases first, so a quick key change (A -> B in one report) reads as up(A), down(B).
  for (uint8_t i = 0; i < pn; i++) {
    if (contains(cur, n, prev[i])) continue;
    const Button b = button_from_usage(prev[i]);
    if (b != BTN_NONE && w < max_out) out[w++] = KeyEvent{b, false};
  }
  for (uint8_t i = 0; i < n; i++) {
    if (contains(prev, pn, cur[i])) continue;
    const Button b = button_from_usage(cur[i]);
    if (b != BTN_NONE && w < max_out) out[w++] = KeyEvent{b, true};
  }

  memcpy(prev, cur, n);
  prev_n_[slot] = n;
  return w;
}

// ---------------------------------------------------------------------------------------
// HidOut
// ---------------------------------------------------------------------------------------
void HidOut::clear() {
  memset(keys_, 0, sizeof(keys_));
  memset(cons_, 0, sizeof(cons_));
  memset(sys_, 0, sizeof(sys_));
  nkeys_ = ncons_ = nsys_ = 0;
  head_ = count_ = 0;
  dropped_ = 0;
}

void HidOut::push(const HidReport& r) {
  if (count_ == kQueueLen) {
    // Every report carries the complete state of its kind, so dropping the oldest
    // can lose a tap but never leaves a key stuck.
    head_ = (uint8_t)((head_ + 1) % kQueueLen);
    count_--;
    dropped_++;
  }
  q_[(head_ + count_) % kQueueLen] = r;
  count_++;
}

bool HidOut::peek(HidReport* out) const {
  if (count_ == 0) return false;
  *out = q_[head_];
  return true;
}

void HidOut::pop() {
  if (count_ == 0) return;
  head_ = (uint8_t)((head_ + 1) % kQueueLen);
  count_--;
}

void HidOut::push_keyboard() {
  HidReport r;
  memset(&r, 0, sizeof(r));
  r.kind = RPT_KEYBOARD;
  r.len = 8;
  uint8_t nk = 0;
  for (uint8_t i = 0; i < nkeys_; i++) {
    r.data[0] |= keys_[i].mods;
    const uint8_t c = keys_[i].code;
    if (c != 0 && nk < 6 && !contains(&r.data[2], nk, c)) r.data[2 + nk++] = c;
  }
  push(r);
}

void HidOut::push_consumer() {
  HidReport r;
  memset(&r, 0, sizeof(r));
  r.kind = RPT_CONSUMER;
  r.len = 2;
  const uint16_t u = ncons_ ? cons_[ncons_ - 1].usage : 0;
  r.data[0] = (uint8_t)(u & 0xFF);
  r.data[1] = (uint8_t)(u >> 8);
  push(r);
}

void HidOut::push_system() {
  HidReport r;
  memset(&r, 0, sizeof(r));
  r.kind = RPT_SYSTEM;
  r.len = 1;
  r.data[0] = nsys_ ? (uint8_t)sys_[nsys_ - 1].usage : 0;
  push(r);
}

void HidOut::stack_press(UsageEntry* st, uint8_t* n, uint16_t usage) {
  for (uint8_t i = 0; i < *n; i++) {
    if (st[i].usage == usage) {
      st[i].refs++;
      return;
    }
  }
  if (*n == kMaxStack) {  // full: drop the oldest entry
    memmove(&st[0], &st[1], sizeof(UsageEntry) * (kMaxStack - 1));
    (*n)--;
  }
  st[*n].usage = usage;
  st[*n].refs = 1;
  (*n)++;
}

bool HidOut::stack_release(UsageEntry* st, uint8_t* n, uint16_t usage) {
  for (uint8_t i = 0; i < *n; i++) {
    if (st[i].usage != usage) continue;
    if (--st[i].refs) return false;
    memmove(&st[i], &st[i + 1], sizeof(UsageEntry) * (*n - i - 1));
    (*n)--;
    return true;
  }
  return false;
}

void HidOut::press(const Action& a) {
  switch (a.kind) {
    case ActKind::Key: {
      for (uint8_t i = 0; i < nkeys_; i++) {
        if (keys_[i].mods == a.mods && keys_[i].code == (uint8_t)a.code) {
          keys_[i].refs++;
          return;
        }
      }
      if (nkeys_ == kMaxKeys) return;
      keys_[nkeys_].mods = a.mods;
      keys_[nkeys_].code = (uint8_t)a.code;
      keys_[nkeys_].refs = 1;
      nkeys_++;
      push_keyboard();
      break;
    }
    case ActKind::Consumer: {
      const uint8_t before = ncons_;
      const uint16_t top = ncons_ ? cons_[ncons_ - 1].usage : 0;
      stack_press(cons_, &ncons_, a.code);
      if (ncons_ != before || cons_[ncons_ - 1].usage != top) push_consumer();
      break;
    }
    case ActKind::System: {
      const uint8_t before = nsys_;
      const uint16_t top = nsys_ ? sys_[nsys_ - 1].usage : 0;
      stack_press(sys_, &nsys_, a.code);
      if (nsys_ != before || sys_[nsys_ - 1].usage != top) push_system();
      break;
    }
    default:
      break;
  }
}

void HidOut::release(const Action& a) {
  switch (a.kind) {
    case ActKind::Key: {
      for (uint8_t i = 0; i < nkeys_; i++) {
        if (keys_[i].mods != a.mods || keys_[i].code != (uint8_t)a.code) continue;
        if (--keys_[i].refs) return;
        memmove(&keys_[i], &keys_[i + 1], sizeof(KeyEntry) * (nkeys_ - i - 1));
        nkeys_--;
        push_keyboard();
        return;
      }
      break;
    }
    case ActKind::Consumer:
      if (stack_release(cons_, &ncons_, a.code)) push_consumer();
      break;
    case ActKind::System:
      if (stack_release(sys_, &nsys_, a.code)) push_system();
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------------------
void Engine::begin(const ButtonConfig* table, HidOut* out) {
  table_ = table;
  out_ = out;
  memset(st_, 0, sizeof(st_));
}

void Engine::fire(State& s, const Action& a) {
  if (a.kind == ActKind::None || out_ == nullptr) return;
  out_->press(a);
  s.cur = a;
  s.active = true;
}

void Engine::unfire(State& s) {
  if (!s.active) return;
  out_->release(s.cur);
  s.active = false;
}

void Engine::on_button(Button b, bool down, uint32_t now_ms) {
  if (b >= BTN_COUNT || table_ == nullptr) return;
  State& s = st_[b];
  const ButtonConfig& c = table_[b];
  const bool has_hold = c.hold.kind != ActKind::None;

  if (down) {
    if (s.down) return;
    if (s.pulse_pending) {  // finish the previous tap before starting a new press
      unfire(s);
      s.pulse_pending = false;
    }
    s.down = true;
    s.hold_fired = false;
    s.t_down = now_ms;
    if (!has_hold) fire(s, c.tap);  // follow the button: held stays held, Windows auto-repeats
    return;
  }

  if (!s.down) return;
  s.down = false;
  if (!has_hold || s.hold_fired) {
    unfire(s);
    return;
  }
  // Short press on a button that also has a hold action: emit the tap now as a short pulse.
  if (c.tap.kind != ActKind::None) {
    fire(s, c.tap);
    s.pulse_pending = true;
    s.pulse_until = now_ms + kTapPulseMs;
  }
}

void Engine::tick(uint32_t now_ms) {
  if (table_ == nullptr) return;
  for (uint8_t b = 0; b < BTN_COUNT; b++) {
    State& s = st_[b];
    const ButtonConfig& c = table_[b];
    if (s.down && !s.hold_fired && c.hold.kind != ActKind::None &&
        (uint32_t)(now_ms - s.t_down) >= c.hold_ms) {
      s.hold_fired = true;
      fire(s, c.hold);
    }
    if (s.pulse_pending && (int32_t)(now_ms - s.pulse_until) >= 0) {
      unfire(s);
      s.pulse_pending = false;
    }
  }
}

void Engine::release_all() {
  for (uint8_t b = 0; b < BTN_COUNT; b++) {
    State& s = st_[b];
    unfire(s);
    s.down = false;
    s.hold_fired = false;
    s.pulse_pending = false;
  }
}

}  // namespace rc
