// config.h -- everything you are expected to customise lives here.
//
// After editing, rebuild and flash (see README.md). The button map below is the factory
// default: the web flasher's "Button mapping" panel (or the `map` console commands) can
// replace it without reflashing. That only works over USB, never over Bluetooth.
#pragma once

#include "keymap.h"

#define RC_FW_VERSION "0.2.1"

// ---------------------------------------------------------------------------------------
// Button map
// ---------------------------------------------------------------------------------------
// Each row: { tap action, hold action, hold time in ms }
//
//   KEY(code [, modifiers])  keyboard key, e.g. KEY(hid::KC_D, hid::MOD_LGUI) = Win+D
//   CONSUMER(usage)          media / browser key, e.g. CONSUMER(hid::CC_VOL_UP)
//   SYSTEM(what)             hid::SYS_SLEEP, hid::SYS_POWER_DOWN, hid::SYS_WAKE
//   NO_ACTION                nothing
//
// With hold = NO_ACTION the tap action follows the button exactly: it is pressed while the
// button is held, so Windows' normal key auto-repeat works (arrows, volume).
// With a hold action, a short press sends `tap` on release and holding for `hold_ms`
// sends `hold` instead.
//
// The order of the rows must match enum rc::Button in keymap.h.
// A map saved from the web flasher takes precedence; `map reset` returns to this table.
namespace rc {
namespace cfg {

using namespace hid;

static const ButtonConfig kKeyMap[BTN_COUNT] = {
    /* Power  */ {CONSUMER(CC_MUTE), SYSTEM(SYS_SLEEP), 1500},  // tap: mute, hold 1.5 s: sleep
    /* Up     */ {KEY(KC_UP), NO_ACTION, 0},
    /* Down   */ {KEY(KC_DOWN), NO_ACTION, 0},
    /* Left   */ {KEY(KC_LEFT), NO_ACTION, 0},
    /* Right  */ {KEY(KC_RIGHT), NO_ACTION, 0},
    /* OK     */ {KEY(KC_ENTER), NO_ACTION, 0},
    /* Back   */ {CONSUMER(CC_AC_BACK), NO_ACTION, 0},          // browser / Explorer / Settings back
    /* Home   */ {KEY(KC_D, MOD_LGUI), NO_ACTION, 0},           // Win+D: show desktop
    /* Menu   */ {KEY(KC_APPLICATION), NO_ACTION, 0},           // context-menu key
    /* TV     */ {CONSUMER(CC_PLAY_PAUSE), NO_ACTION, 0},
    /* Vol+   */ {CONSUMER(CC_VOL_UP), NO_ACTION, 0},
    /* Vol-   */ {CONSUMER(CC_VOL_DOWN), NO_ACTION, 0},
    /* Mic    */ {KEY(KC_H, MOD_LGUI), NO_ACTION, 0},           // Win+H: Windows voice typing
};

static_assert(sizeof(kKeyMap) / sizeof(kKeyMap[0]) == BTN_COUNT,
              "kKeyMap must have exactly one row per rc::Button");

}  // namespace cfg
}  // namespace rc

// ---------------------------------------------------------------------------------------
// Pairing
// ---------------------------------------------------------------------------------------
// Pairing is only allowed while a "pairing window" is open:
//   * always, while no remote is paired yet;
//   * for RC_PAIR_WINDOW_MS after every power-up or reset (unplug/replug or tap RST);
//   * for RC_PAIR_WINDOW_MS after the `pair` command on the serial console.
// Outside the window the bridge only talks to the remote it already bonded with.
#define RC_PAIR_WINDOW_MS (60UL * 1000UL)

// Advertised names accepted while pairing (case-insensitive prefix match). Taken from
// MoteDeck's device profile for the Xiaomi Bluetooth Remote 2 / 2 Pro.
#define RC_PAIR_NAME_PREFIXES \
  { "MI RC", "Xiaomi Bluetooth Remote", "\xE5\xB0\x8F\xE7\xB1\xB3\xE8\x93\x9D\xE7\x89\x99" /* 小米蓝牙 */ }

// Ignore remotes weaker than this while pairing (keeps you from pairing a neighbour's).
#define RC_PAIR_MIN_RSSI (-80)

// ---------------------------------------------------------------------------------------
// USB identity shown in Windows' Device Manager
// ---------------------------------------------------------------------------------------
#define RC_USB_MANUFACTURER "RC003 Bridge"
#define RC_USB_PRODUCT "Xiaomi Remote Bridge"

// ---------------------------------------------------------------------------------------
// Status LED
// ---------------------------------------------------------------------------------------
// SuperMini / "Pro Micro" nRF52840: blue LED on P0.15 (Arduino pin 24 with the Feather
// nRF52840 variant). Adafruit Feather nRF52840: LED_BUILTIN (P1.15). Both are driven.
#define RC_LED_PIN_A 24
#define RC_LED_PIN_B LED_BUILTIN
#define RC_LED_ACTIVE_HIGH 1

// The LED shows what the bridge is doing for this many seconds after power-up, and again
// after every change (pairing opened, remote connected or lost, battery low, pair again),
// then goes dark until the next change. 0 keeps it showing all the time.
#define RC_LED_ON_SECONDS 10

// Battery level (percent) at or below which the LED warns while the remote is connected.
#define RC_LOW_BATTERY_PCT 15

// ---------------------------------------------------------------------------------------
// Behaviour
// ---------------------------------------------------------------------------------------
// When the PC is asleep, a button press wakes it and that press is swallowed (so OK does
// not also press Enter on the lock screen).
#define RC_WAKE_ON_BUTTON 1

// Allow the key map to be changed and saved over the USB serial console (`map try`,
// `map save`, `map reset`; used by the web flasher). Never possible over Bluetooth.
// 0: the table above is the only map, and a map saved earlier is ignored.
#define RC_ALLOW_USB_REMAP 1

// Hardware watchdog: reboot if the main loop stalls for this long.
#define RC_WATCHDOG_SECONDS 8
