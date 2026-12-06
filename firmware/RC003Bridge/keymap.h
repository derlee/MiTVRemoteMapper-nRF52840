// keymap.h -- platform-independent core of the RC003 bridge.
//
// Nothing in this file (or keymap.cpp) touches Arduino, Bluefruit or TinyUSB, so the
// whole button pipeline can be unit-tested on a PC (see ../../test/).
//
//   BLE HID report  -->  ReportDecoder  -->  (Button, down/up)
//                   -->  Engine (tap / hold logic, per-button config)
//                   -->  HidOut (aggregates actions into USB HID reports, FIFO)
//                   -->  usb_out.cpp sends them to Windows
//
// Security note: the bridge never forwards raw key codes from the remote. Every remote
// button is translated through the 13-entry key map (defaults in config.h, optionally
// replaced over the USB serial console), so even a hostile device that managed to pair
// could only trigger those 13 configured actions, never type arbitrary text.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace rc {

// ---------------------------------------------------------------------------------------
// Physical buttons on the Xiaomi Bluetooth Remote 2 / 2 Pro (RC001 / RC003)
// ---------------------------------------------------------------------------------------
enum Button : uint8_t {
  BTN_POWER = 0,
  BTN_UP,
  BTN_DOWN,
  BTN_LEFT,
  BTN_RIGHT,
  BTN_OK,
  BTN_BACK,
  BTN_HOME,
  BTN_MENU,
  BTN_TV,
  BTN_VOL_UP,
  BTN_VOL_DOWN,
  BTN_MIC,
  BTN_COUNT,
  BTN_NONE = 0xFF
};

const char* button_name(Button b);

// Keyboard-page usage sent by the remote --> button. Returns BTN_NONE for unknown codes.
// Several buttons have an alternate code seen on some remote firmware revisions.
Button button_from_usage(uint8_t usage);

// ---------------------------------------------------------------------------------------
// USB HID codes used by actions (HID Usage Tables 1.5)
// ---------------------------------------------------------------------------------------
namespace hid {
// Keyboard modifiers (bit mask)
static const uint8_t MOD_LCTRL = 0x01, MOD_LSHIFT = 0x02, MOD_LALT = 0x04, MOD_LGUI = 0x08;
static const uint8_t MOD_RCTRL = 0x10, MOD_RSHIFT = 0x20, MOD_RALT = 0x40, MOD_RGUI = 0x80;

// Keyboard page (0x07)
static const uint8_t KC_A = 0x04, KC_D = 0x07, KC_H = 0x0B, KC_L = 0x0F, KC_M = 0x10;
static const uint8_t KC_ENTER = 0x28, KC_ESC = 0x29, KC_BACKSPACE = 0x2A, KC_TAB = 0x2B;
static const uint8_t KC_SPACE = 0x2C, KC_COMMA = 0x36, KC_GRAVE = 0x35;
static const uint8_t KC_F1 = 0x3A, KC_F5 = 0x3E, KC_F8 = 0x41, KC_F11 = 0x44, KC_F12 = 0x45;
static const uint8_t KC_F13 = 0x68, KC_F14 = 0x69, KC_F15 = 0x6A, KC_F16 = 0x6B;
static const uint8_t KC_HOME = 0x4A, KC_PAGE_UP = 0x4B, KC_END = 0x4D, KC_PAGE_DOWN = 0x4E;
static const uint8_t KC_RIGHT = 0x4F, KC_LEFT = 0x50, KC_DOWN = 0x51, KC_UP = 0x52;
static const uint8_t KC_APPLICATION = 0x65;  // the "context menu" key

// Consumer page (0x0C)
static const uint16_t CC_PLAY_PAUSE = 0x00CD, CC_NEXT = 0x00B5, CC_PREV = 0x00B6;
static const uint16_t CC_STOP = 0x00B7, CC_MUTE = 0x00E2;
static const uint16_t CC_VOL_UP = 0x00E9, CC_VOL_DOWN = 0x00EA;
static const uint16_t CC_AC_SEARCH = 0x0221, CC_AC_HOME = 0x0223, CC_AC_BACK = 0x0224;
static const uint16_t CC_AC_FORWARD = 0x0225, CC_AC_REFRESH = 0x0227;

// Generic Desktop "System Control" -- values for the 2-bit field in our descriptor
static const uint16_t SYS_POWER_DOWN = 1, SYS_SLEEP = 2, SYS_WAKE = 3;
}  // namespace hid

// ---------------------------------------------------------------------------------------
// Actions and per-button configuration
// ---------------------------------------------------------------------------------------
enum class ActKind : uint8_t { None = 0, Key, Consumer, System };

struct Action {
  ActKind kind;
  uint8_t mods;   // Key: modifier mask (may be used alone with code 0)
  uint16_t code;  // Key: keyboard usage; Consumer: consumer usage; System: hid::SYS_*
};

inline bool operator==(const Action& a, const Action& b) {
  return a.kind == b.kind && a.mods == b.mods && a.code == b.code;
}
inline bool operator!=(const Action& a, const Action& b) { return !(a == b); }

// Helpers for writing the table in config.h
static const Action NO_ACTION = {ActKind::None, 0, 0};
inline constexpr Action KEY(uint8_t code, uint8_t mods = 0) { return Action{ActKind::Key, mods, code}; }
inline constexpr Action CONSUMER(uint16_t usage) { return Action{ActKind::Consumer, 0, usage}; }
inline constexpr Action SYSTEM(uint16_t what) { return Action{ActKind::System, 0, what}; }

struct ButtonConfig {
  Action tap;        // action for a press (or a short press when `hold` is set)
  Action hold;       // NO_ACTION: `tap` simply follows the button (held = held, auto-repeat works)
  uint16_t hold_ms;  // how long to hold before `hold` fires (ignored without a hold action)
};

// ---------------------------------------------------------------------------------------
// Key map record: the format of /rc003/keymap.bin and of the `map get` / `map try`
// console commands (sent as hex). All fields little-endian.
//
//   0  u32  magic "RCKM" (0x4D4B4352)
//   4  u8   format version (1)
//   5  u8   button count (BTN_COUNT)
//   6  u16  reserved, 0
//   8  BTN_COUNT x 10 bytes, in enum Button order:
//        tap  {u8 kind, u8 mods, u16 code}, hold {u8 kind, u8 mods, u16 code}, u16 hold_ms
//   N  u32  CRC-32 (IEEE, as zlib) of every byte before it
// ---------------------------------------------------------------------------------------
static const uint32_t kMapMagic = 0x4D4B4352;
static const uint8_t kMapVersion = 1;
static const size_t kMapEntrySize = 10;
static const size_t kMapRecordSize = 8 + BTN_COUNT * kMapEntrySize + 4;  // 142
static const uint16_t kMinHoldMs = 100, kMaxHoldMs = 10000;

uint32_t crc32(const uint8_t* data, size_t len);

// nullptr if `c` is a configuration the USB side can send, else a short reason.
// Keys: usage 0x00..0xE7 (0 only together with modifiers); consumer: 0x001..0x3FF (the
// range our report descriptor declares); system: 1..3; hold time 100..10000 ms when a hold
// action is set, else 0.
const char* validate_button(const ButtonConfig& c);

void encode_map(const ButtonConfig* map, uint8_t out[kMapRecordSize]);

// Checks size, magic, version, count, CRC and every entry. Writes `out` only when the whole
// record is valid. Returns nullptr on success, else a reason; *bad_button is set to the
// offending button (or BTN_NONE when the record as a whole is wrong).
const char* decode_map(const uint8_t* rec, size_t len, ButtonConfig* out, Button* bad_button);

// Lower-case hex without separators; `out` needs 2*len+1 bytes (NUL-terminated).
void hex_encode(const uint8_t* data, size_t len, char* out);
// Exactly 2*max hex digits (either case) -> bytes. Returns the byte count, or 0 on any error.
size_t hex_decode(const char* hex, uint8_t* out, size_t max);

// ---------------------------------------------------------------------------------------
// ReportDecoder: HID input report values (as received over GATT, no report ID) -> events
// ---------------------------------------------------------------------------------------
struct KeyEvent {
  Button button;
  bool down;
};

class ReportDecoder {
 public:
  static const uint8_t kSlots = 8;  // one per subscribed Report characteristic

  ReportDecoder() { reset(); }
  void reset();
  void reset_slot(uint8_t slot);

  // Decode one notification from Report characteristic `slot`.
  // Writes at most `max_out` events into `out` and returns how many were written.
  size_t feed(uint8_t slot, const uint8_t* data, size_t len, KeyEvent* out, size_t max_out);

 private:
  uint8_t prev_[kSlots][6];
  uint8_t prev_n_[kSlots];
};

// ---------------------------------------------------------------------------------------
// HidOut: keeps the set of active actions and queues one USB report per change
// ---------------------------------------------------------------------------------------
enum ReportKind : uint8_t { RPT_KEYBOARD = 1, RPT_CONSUMER = 2, RPT_SYSTEM = 3 };

struct HidReport {
  uint8_t kind;     // ReportKind
  uint8_t len;      // payload length in bytes
  uint8_t data[8];  // keyboard: [mods, 0, k1..k6]; consumer: usage LE; system: 1 byte
};

class HidOut {
 public:
  static const uint8_t kMaxKeys = 8;
  static const uint8_t kMaxStack = 4;
  static const uint8_t kQueueLen = 32;

  HidOut() { clear(); }

  void press(const Action& a);
  void release(const Action& a);
  void clear();  // forget everything (no reports queued)

  // FIFO of reports waiting to be sent. peek() then pop() after a successful send.
  bool peek(HidReport* out) const;
  void pop();
  uint8_t queued() const { return count_; }
  uint32_t dropped() const { return dropped_; }

 private:
  struct KeyEntry {
    uint8_t mods;
    uint8_t code;
    uint8_t refs;
  };
  struct UsageEntry {
    uint16_t usage;
    uint8_t refs;
  };

  void push_keyboard();
  void push_consumer();
  void push_system();
  void push(const HidReport& r);
  static void stack_press(UsageEntry* st, uint8_t* n, uint16_t usage);
  static bool stack_release(UsageEntry* st, uint8_t* n, uint16_t usage);

  KeyEntry keys_[kMaxKeys];
  uint8_t nkeys_;
  UsageEntry cons_[kMaxStack];
  uint8_t ncons_;
  UsageEntry sys_[kMaxStack];
  uint8_t nsys_;

  HidReport q_[kQueueLen];
  uint8_t head_, count_;
  uint32_t dropped_;
};

// ---------------------------------------------------------------------------------------
// Engine: per-button tap / hold behaviour on top of HidOut
// ---------------------------------------------------------------------------------------
class Engine {
 public:
  static const uint16_t kTapPulseMs = 30;  // how long a generated tap stays pressed

  void begin(const ButtonConfig* table, HidOut* out);
  void on_button(Button b, bool down, uint32_t now_ms);
  void tick(uint32_t now_ms);
  void release_all();
  bool is_down(Button b) const { return b < BTN_COUNT && st_[b].down; }

 private:
  struct State {
    bool down;
    bool hold_fired;
    bool active;          // `cur` is currently pressed on the HID side
    bool pulse_pending;   // a generated tap is waiting for its release
    uint32_t t_down;
    uint32_t pulse_until;
    Action cur;
  };

  void fire(State& s, const Action& a);
  void unfire(State& s);

  const ButtonConfig* table_ = nullptr;
  HidOut* out_ = nullptr;
  State st_[BTN_COUNT];
};

}  // namespace rc
