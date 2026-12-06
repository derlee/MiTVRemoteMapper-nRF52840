// console.cpp -- see console.h
#include "console.h"

#include <Adafruit_TinyUSB.h>
#include <Arduino.h>
#include <string.h>

#include "config.h"
#include "keymap_store.h"
#include "remote_link.h"
#include "status_led.h"
#include "usb_out.h"

namespace console {

// Long enough for "map try " + 284 hex digits.
static char g_line[320];
static uint16_t g_len = 0;
static bool g_overflow = false;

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
  Serial.print("Button map (");
  Serial.print(kmstore::source_name(kmstore::source()));
  Serial.println("):");
  const rc::ButtonConfig* map = kmstore::table();
  for (uint8_t b = 0; b < rc::BTN_COUNT; b++) {
    const rc::ButtonConfig& c = map[b];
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
  led::print_status(Serial);
}

static void cmd_help() {
  Serial.println("Commands: help, status, pair, forget, raw on|off, keys, dfu, reboot, version,");
  Serial.println("          map get | map try <hex> | map save | map reset,");
  Serial.println("          led high | led low | led auto  (test the LED pins)");
}

// ---------------------------------------------------------------------------------------
// Machine-readable commands for the web flasher. Replies are one line starting with '@':
//   version         -> @ver <firmware> map<format>[ locked]
//   map get         -> @map <hex record> <defaults|saved|unsaved>
//   map try <hex>   -> @ok try <source>    use this map now (RAM only, lost on reset)
//   map save        -> @ok save            write the live map to flash
//   map reset       -> @ok reset           delete the saved map, back to config.h
//   any failure     -> @err [<button>: ]<reason>   (the live map is left unchanged)
// ---------------------------------------------------------------------------------------
static void reply_err(const char* why, rc::Button bad) {
  Serial.print("@err ");
  if (bad != rc::BTN_NONE) {
    Serial.print(rc::button_name(bad));
    Serial.print(": ");
  }
  Serial.println(why);
}

static void cmd_version() {
  Serial.print("@ver " RC_FW_VERSION " map");
  Serial.print(rc::kMapVersion);
  Serial.println(RC_ALLOW_USB_REMAP ? "" : " locked");
}

static void cmd_map(const char* arg) {
  if (!strcmp(arg, "get")) {
    uint8_t rec[rc::kMapRecordSize];
    char hex[2 * rc::kMapRecordSize + 1];
    rc::encode_map(kmstore::table(), rec);
    rc::hex_encode(rec, sizeof(rec), hex);
    Serial.print("@map ");
    Serial.print(hex);
    Serial.print(' ');
    Serial.println(kmstore::source_name(kmstore::source()));
  } else if (!strncmp(arg, "try ", 4)) {
    rc::Button bad;
    const char* why = kmstore::try_hex(arg + 4, &bad);
    if (why) {
      reply_err(why, bad);
    } else {
      Serial.print("@ok try ");
      Serial.println(kmstore::source_name(kmstore::source()));
    }
  } else if (!strcmp(arg, "save")) {
    const char* why = kmstore::save();
    if (why) reply_err(why, rc::BTN_NONE);
    else Serial.println("@ok save");
  } else if (!strcmp(arg, "reset")) {
    const char* why = kmstore::reset();
    if (why) reply_err(why, rc::BTN_NONE);
    else Serial.println("@ok reset");
  } else {
    reply_err("usage: map get | map try <hex> | map save | map reset", rc::BTN_NONE);
  }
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
  } else if (!strcmp(line, "version")) {
    cmd_version();
  } else if (!strcmp(line, "map")) {
    cmd_map("");
  } else if (!strncmp(line, "map ", 4)) {
    cmd_map(line + 4);
  } else if (!strcmp(line, "led high")) {
    led::force(led::FORCE_HIGH);
    Serial.println("LED pins held HIGH ('led auto' to go back).");
  } else if (!strcmp(line, "led low")) {
    led::force(led::FORCE_LOW);
    Serial.println("LED pins held LOW ('led auto' to go back).");
  } else if (!strcmp(line, "led auto") || !strcmp(line, "led")) {
    if (!strcmp(line, "led auto")) led::force(led::FORCE_NONE);
    led::print_status(Serial);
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
      if (g_overflow) {
        Serial.println("@err line too long");
      } else {
        run(g_line);
      }
      g_len = 0;
      g_overflow = false;
    } else if (g_len < sizeof(g_line) - 1) {
      g_line[g_len++] = (char)c;
    } else {
      g_overflow = true;
    }
  }
}

}  // namespace console
