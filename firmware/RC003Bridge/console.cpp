// console.cpp -- see console.h
#include "console.h"

#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "remote_link.h"
#include "usb_out.h"

namespace console {

static char g_line[48];
static uint8_t g_len = 0;

static void print_action(const rc::Action& a) {
  switch (a.kind) {
    case rc::ActKind::None:
      Serial.print("-");
      break;
    case rc::ActKind::Key:
      Serial.print("key 0x");
      Serial.print(a.code, HEX);
      if (a.mods) {
        Serial.print(" mods 0x");
        Serial.print(a.mods, HEX);
      }
      break;
    case rc::ActKind::Consumer:
      Serial.print("consumer 0x");
      Serial.print(a.code, HEX);
      break;
    case rc::ActKind::System:
      Serial.print(a.code == rc::hid::SYS_SLEEP ? "system sleep"
                   : a.code == rc::hid::SYS_POWER_DOWN ? "system power-down"
                                                       : "system wake");
      break;
  }
}

static void cmd_keys() {
  for (uint8_t b = 0; b < rc::BTN_COUNT; b++) {
    const rc::ButtonConfig& c = rc::cfg::kKeyMap[b];
    Serial.print("  ");
    Serial.print(rc::button_name((rc::Button)b));
    Serial.print("\t tap: ");
    print_action(c.tap);
    if (c.hold.kind != rc::ActKind::None) {
      Serial.print("\t hold ");
      Serial.print(c.hold_ms);
      Serial.print(" ms: ");
      print_action(c.hold);
    }
    Serial.println();
  }
}

static void cmd_status() {
  Serial.print("RC003 Bridge ");
  Serial.println(RC_FW_VERSION);
  remote::print_status(Serial);
  Serial.print("USB           : ");
  Serial.println(!usbout::mounted() ? "not configured" : usbout::suspended() ? "suspended" : "ready");
}

static void cmd_help() {
  Serial.println("Commands: help, status, pair, forget, raw on|off, keys, dfu, reboot");
}

static void run(char* line) {
  // trim
  while (*line == ' ') line++;
  size_t n = strlen(line);
  while (n && (line[n - 1] == ' ' || line[n - 1] == '\r')) line[--n] = 0;
  if (n == 0) return;

  if (!strcmp(line, "help") || !strcmp(line, "?")) {
    cmd_help();
  } else if (!strcmp(line, "status")) {
    cmd_status();
  } else if (!strcmp(line, "pair")) {
    remote::open_pairing_window(RC_PAIR_WINDOW_MS);
    Serial.println("Pairing open for 60 s: hold Home + Menu on the remote for ~5 s.");
  } else if (!strcmp(line, "forget")) {
    remote::forget();
    Serial.println("Bond deleted. Pairing is open: hold Home + Menu on the remote for ~5 s.");
  } else if (!strcmp(line, "raw on")) {
    remote::set_raw_log(true);
    Serial.println("Raw HID report logging on.");
  } else if (!strcmp(line, "raw off")) {
    remote::set_raw_log(false);
    Serial.println("Raw HID report logging off.");
  } else if (!strcmp(line, "keys")) {
    cmd_keys();
  } else if (!strcmp(line, "dfu")) {
    Serial.println("Rebooting into the UF2 bootloader...");
    Serial.flush();
    delay(100);
    enterUf2Dfu();
  } else if (!strcmp(line, "reboot")) {
    Serial.println("Rebooting...");
    Serial.flush();
    delay(100);
    NVIC_SystemReset();
  } else {
    Serial.print("Unknown command: ");
    Serial.println(line);
    cmd_help();
  }
}

void task() {
  while (Serial.available() > 0) {
    const int c = Serial.read();
    if (c < 0) break;
    if (c == '\n' || c == '\r') {
      g_line[g_len] = 0;
      run(g_line);
      g_len = 0;
    } else if (g_len < sizeof(g_line) - 1) {
      g_line[g_len++] = (char)c;
    }
  }
}

}  // namespace console
