// RC003 Bridge -- makes every button of the Xiaomi Bluetooth Remote 2 Pro (RC003) / 2 (RC001)
// work on Windows, with no software or driver on the PC.
//
// The nRF52840 pairs with the remote over Bluetooth LE (as a central, like a TV would) and
// appears to the PC as an ordinary USB keyboard + media-key device. Back, Vol+ and Vol-
// -- which Windows' own Bluetooth keyboard driver throws away -- are translated into
// standard keys that Windows understands.
//
// Board : SuperMini / "Pro Micro" nRF52840 (UF2 bootloader with SoftDevice S140 6.1.1)
// Core  : Adafruit nRF52 Arduino core, board "Adafruit Feather nRF52840 Express"
//
// Customise buttons from the web flasher's "Button mapping" panel (no reflash), or change the
// defaults in config.h. Build/flash instructions: ../../README.md

#include <Adafruit_TinyUSB.h>
#include <Arduino.h>

#include "config.h"
#include "console.h"
#include "keymap.h"
#include "keymap_store.h"
#include "remote_link.h"
#include "status_led.h"
#include "usb_out.h"

static rc::HidOut g_hid;
static rc::Engine g_engine;
static uint32_t g_swallow_mask = 0;  // buttons whose current press woke the PC
static int g_battery_pct = -1;

// ---------------------------------------------------------------------------------------
// Watchdog: resets the board if loop() stops running (USB re-enumerates, BLE reconnects)
// ---------------------------------------------------------------------------------------
static void watchdog_start() {
  NRF_WDT->CONFIG = (WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos) |
                    (WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos);
  NRF_WDT->CRV = (uint32_t)RC_WATCHDOG_SECONDS * 32768UL - 1;
  NRF_WDT->RREN = WDT_RREN_RR0_Msk;
  NRF_WDT->TASKS_START = 1;
}

static void watchdog_feed() { NRF_WDT->RR[0] = WDT_RR_RR_Reload; }

// ---------------------------------------------------------------------------------------
// Events from the Bluetooth side
// ---------------------------------------------------------------------------------------
static void print_hex(const uint8_t* d, uint8_t n) {
  for (uint8_t i = 0; i < n; i++) {
    if (d[i] < 0x10) Serial.print('0');
    Serial.print(d[i], HEX);
    Serial.print(' ');
  }
}

static void handle_button(rc::Button b, bool down) {
  const uint32_t bit = 1UL << b;

#if RC_WAKE_ON_BUTTON
  if (down && usbout::suspended()) {
    // PC is asleep: this press only wakes it.
    usbout::wake();
    g_swallow_mask |= bit;
    Serial.print("wake: ");
    Serial.println(rc::button_name(b));
    return;
  }
#endif
  if (g_swallow_mask & bit) {
    if (!down) g_swallow_mask &= ~bit;
    return;
  }

  g_engine.on_button(b, down, millis());
  if (down) led::flash(40);

  Serial.print("key: ");
  Serial.print(rc::button_name(b));
  Serial.println(down ? " down" : " up");
}

static void handle_event(const remote::Event& e) {
  switch (e.type) {
    case remote::EV_BUTTON:
      handle_button((rc::Button)e.button, e.down != 0);
      break;

    case remote::EV_CONNECTED:
      Serial.println("remote: connected and ready");
      break;

    case remote::EV_DISCONNECTED:
      g_engine.release_all();  // never leave a key held on the PC
      g_swallow_mask = 0;
      g_battery_pct = -1;
      Serial.print("remote: disconnected (reason 0x");
      Serial.print(e.value, HEX);
      Serial.println(")");
      break;

    case remote::EV_BATTERY:
      g_battery_pct = e.value;
      Serial.print("remote: battery ");
      Serial.print(e.value);
      Serial.println(" %");
      break;

    case remote::EV_RAW:
      Serial.print("raw[");
      Serial.print(e.value);
      Serial.print("]: ");
      print_hex(e.data, e.len);
      Serial.println();
      break;

    case remote::EV_LOG:
      Serial.print("remote: ");
      Serial.println(remote::log_text(e.value));
      break;

    default:
      break;
  }
}

// Runs right before the live key map is replaced (`map try` / `map reset`): never leave a
// key from the old map held on the PC, and start every button from scratch.
static void before_keymap_change() {
  g_engine.release_all();
  g_swallow_mask = 0;
}

static void update_led() {
  if (remote::bond_lost()) {
    led::set_mode(led::MODE_BOND_LOST);
  } else if (remote::state() == remote::ST_READY) {
    led::set_mode(led::MODE_CONNECTED);
  } else if (remote::pairing_open()) {
    led::set_mode(led::MODE_PAIRING);
  } else {
    led::set_mode(led::MODE_WAITING);
  }
  led::set_low_battery(g_battery_pct >= 0 && g_battery_pct <= RC_LOW_BATTERY_PCT);
}

// ---------------------------------------------------------------------------------------
// Arduino entry points
// ---------------------------------------------------------------------------------------
void setup() {
  usbout::begin();  // first, so the HID interface is part of the very first enumeration
  Serial.begin(115200);
  led::begin();

  remote::begin();  // mounts the internal file system
  kmstore::begin(before_keymap_change);
  g_engine.begin(kmstore::table(), &g_hid);
  watchdog_start();

  Serial.println("RC003 Bridge " RC_FW_VERSION " -- type 'help' for commands");
}

void loop() {
  watchdog_feed();

  remote::Event e;
  while (remote::poll(&e)) handle_event(e);
  remote::task();

  g_engine.tick(millis());

  if (usbout::task(g_hid) == usbout::USB_REMOUNTED) {
    // Fresh host session (plugged in, PC rebooted): drop anything left over.
    g_engine.release_all();
    g_hid.clear();
    g_swallow_mask = 0;
  }

  console::task();
  update_led();
  led::task();

  delay(1);  // let the BLE and USB tasks run; 1 ms is far below the remote's report rate
}
