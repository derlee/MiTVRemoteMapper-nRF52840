// status_led.cpp -- see status_led.h
#include "status_led.h"

#include <Arduino.h>

#include "config.h"

namespace led {

static Mode g_mode = MODE_PAIRING;
static bool g_low_batt = false;
static uint32_t g_flash_until = 0;
static int g_last_level = -1;

static void write_level(bool on) {
  const int lv = on == (RC_LED_ACTIVE_HIGH != 0) ? HIGH : LOW;
  if (lv == g_last_level) return;
  g_last_level = lv;
  digitalWrite(RC_LED_PIN_A, lv);
  digitalWrite(RC_LED_PIN_B, lv);
}

void begin() {
  pinMode(RC_LED_PIN_A, OUTPUT);
  pinMode(RC_LED_PIN_B, OUTPUT);
  write_level(false);
}

void set_mode(Mode m) { g_mode = m; }
void set_low_battery(bool low) { g_low_batt = low; }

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

void task() {
  const uint32_t now = millis();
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
