// remote_link.h -- Bluetooth LE side: find, pair, bond and listen to the Xiaomi remote.
//
// Runs on the nRF52840's SoftDevice (S140) through Adafruit Bluefruit, as a BLE central.
// Button events are handed to the main loop through a FreeRTOS queue (see poll()).
#pragma once

#include <Arduino.h>
#include <stdint.h>

#include "keymap.h"

namespace remote {

enum EventType : uint8_t {
  EV_BUTTON = 1,    // button/down valid
  EV_CONNECTED,     // remote is connected, secured and subscribed
  EV_DISCONNECTED,  // value = HCI reason code
  EV_BATTERY,       // value = percent
  EV_RAW,           // raw HID report (only while raw logging is on)
  EV_LOG,           // value = LogCode (messages produced in BLE callbacks)
};

enum LogCode : uint8_t {
  LOG_PAIRING_START = 1,
  LOG_PAIRED,
  LOG_PAIR_FAILED,
  LOG_SECURING,
  LOG_ENCRYPT_FAILED,
  LOG_REJECTED_UNKNOWN,
  LOG_NO_HID,
  LOG_BOND_LOST,
};

struct Event {
  uint8_t type;
  uint8_t button;
  uint8_t down;
  uint8_t value;
  uint8_t len;
  uint8_t data[8];
};

enum State : uint8_t {
  ST_OFF = 0,
  ST_SCANNING,
  ST_CONNECTING,
  ST_SECURING,     // bonded remote: encrypting with the stored key
  ST_PAIRING,      // new remote: Just Works pairing in progress
  ST_DISCOVERING,  // reading the remote's GATT table
  ST_READY,        // receiving buttons
};

void begin();
void task();  // call from loop(): timeouts and scanner supervision
bool poll(Event* ev);

void open_pairing_window(uint32_t ms);
bool pairing_open();
uint32_t pairing_ms_left();

bool has_bound_remote();
bool bond_lost();  // the bonded remote refused our key -- it must be paired again
void forget();     // delete the bond; pairing opens until a new remote pairs

State state();
const char* state_name(State s);
int battery();  // percent, -1 if unknown
void set_raw_log(bool on);
bool raw_log();
const char* log_text(uint8_t code);
void print_status(Print& out);

}  // namespace remote
