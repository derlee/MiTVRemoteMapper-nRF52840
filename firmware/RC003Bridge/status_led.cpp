// status_led.cpp -- see status_led.h
#include "status_led.h"

#include <Arduino.h>

#include "config.h"

namespace led {

static Mode g_mode = MODE_PAIRING;
static bool g_low_batt = false;
static uint32_t g_flash_until = 0;
static int g_last_level = -1;
static uint32_t g_awake_since = 0;  // when the LED last started showing the state
static bool g_dark = false;         // latched, so a millis() wrap cannot light it again
static uint32_t g_wakes = 0;        // how often the pattern was shown again (diagnostics)
static Force g_force = FORCE_NONE;

static void wake() {
  g_awake_since = millis();
  g_dark = false;
  g_wakes++;
}

static bool dark(uint32_t now) {
  const uint32_t on_ms = (uint32_t)RC_LED_ON_SECONDS * 1000UL;
  if (on_ms != 0 && !g_dark && now - g_awake_since >= on_ms) g_dark = true;
  return g_dark;
}

static void write_raw(int lv) {
  if (lv == g_last_level) return;
  g_last_level = lv;
  digitalWrite(RC_LED_PIN_A, lv);
  digitalWrite(RC_LED_PIN_B, lv);
}

static void write_level(bool on) { write_raw(on == (RC_LED_ACTIVE_HIGH != 0) ? HIGH : LOW); }

void begin() {
  pinMode(RC_LED_PIN_A, OUTPUT);
  pinMode(RC_LED_PIN_B, OUTPUT);
  write_level(false);
  wake();
}

void set_mode(Mode m) {
  if (m != g_mode) wake();
  g_mode = m;
}

void set_low_battery(bool low) {
  if (low != g_low_batt) wake();
  g_low_batt = low;
}

void flash(uint16_t ms) {
  uint32_t until = millis() + ms;
  if (until == 0) until = 1;
  g_flash_until = until;
}

// `count` blips of `on_ms`, `gap_ms` apart, repeating every `period_ms`.
static bool blips(uint32_t now, uint32_t period_ms, uint8_t count, uint32_t on_ms, uint32_t gap_ms) {
  const uint32_t t = now % period_ms;
  for (uint8_t i = 0; i < count; i++) {
    const uint32_t start = i * (on_ms + gap_ms);
    if (t >= start && t < start + on_ms) return true;
  }
  return false;
}

void force(Force f) {
  g_force = f;
  if (f == FORCE_NONE) wake();  // show the current pattern again
}

void print_status(Print& out) {
  static const char* const kModes[] = {"pairing", "waiting for remote", "connected", "pair again"};
  const uint32_t now = millis();
  out.print("LED           : ");
  if (g_force != FORCE_NONE) {
    out.print(g_force == FORCE_HIGH ? "forced HIGH" : "forced LOW");
  } else {
    out.print(kModes[g_mode]);
    if (g_low_batt) out.print(", low battery");
    if (dark(now)) {
      out.print(", dark");
    } else if (RC_LED_ON_SECONDS) {
      out.print(", showing ");
      out.print(((uint32_t)RC_LED_ON_SECONDS * 1000UL - (now - g_awake_since) + 999) / 1000);
      out.print(" s more");
    }
    out.print(", shown ");
    out.print(g_wakes);
    out.print("x since boot");
  }
  out.print(", pins ");
  out.print(g_last_level == HIGH ? "HIGH" : "LOW");
  out.println(RC_LED_ACTIVE_HIGH ? " (lit when HIGH)" : " (lit when LOW)");
}

void task() {
  const uint32_t now = millis();
  if (g_force != FORCE_NONE) {
    write_raw(g_force == FORCE_HIGH ? HIGH : LOW);
    return;
  }
  if (dark(now)) {
    g_flash_until = 0;
    write_level(false);
    return;
  }
  if (g_flash_until) {
    if ((int32_t)(g_flash_until - now) > 0) {
      write_level(true);
      return;
    }
    g_flash_until = 0;
  }

  bool on = false;
  switch (g_mode) {
    case MODE_PAIRING: on = (now % 200) < 100; break;
    case MODE_WAITING: on = blips(now, 3000, 1, 25, 0); break;
    case MODE_CONNECTED: on = g_low_batt && blips(now, 4000, 2, 60, 140); break;
    case MODE_BOND_LOST: on = blips(now, 1500, 3, 60, 120); break;
  }
  write_level(on);
}

}  // namespace led
