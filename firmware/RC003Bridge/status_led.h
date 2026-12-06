// status_led.h -- one LED tells you what the bridge is doing.
//
//   fast blink (5/s)        pairing: no remote yet, or pairing window open
//   short blip every 3 s    paired remote is asleep / out of range (normal when idle)
//   off                     remote connected; a short flash on every button press
//   double blip every 4 s   connected, remote battery low
//   triple blip every 1.5 s remote rejected our key: pair it again
//
// The pattern shows for RC_LED_ON_SECONDS after power-up and after every change, then the
// LED goes dark (button flashes too) until the next change.
#pragma once

#include <stdint.h>

class Print;

namespace led {

enum Mode : uint8_t { MODE_PAIRING, MODE_WAITING, MODE_CONNECTED, MODE_BOND_LOST };

void begin();
void set_mode(Mode m);
void set_low_battery(bool low);
void flash(uint16_t ms);  // brief feedback, e.g. on a button press
void task();              // call every loop()

// Diagnostics (console `led`): drive both LED pins to a fixed level, or back to automatic.
enum Force : uint8_t { FORCE_NONE, FORCE_HIGH, FORCE_LOW };
void force(Force f);
void print_status(Print& out);  // one "LED           : ..." line for `status`

}  // namespace led
