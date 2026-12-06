// keymap_store.h -- the live key map: config.h defaults, optionally replaced by a map saved
// in the board's flash (/rc003/keymap.bin) over the USB serial console.
//
// The map can only be changed from the USB side (console commands `map try|save|reset`),
// never over Bluetooth. Whoever can send those commands can also reflash the board, so this
// adds no new way in. Set RC_ALLOW_USB_REMAP to 0 in config.h to turn it off.
#pragma once

#include "keymap.h"

namespace kmstore {

enum Source : uint8_t {
  SRC_DEFAULTS = 0,  // config.h, nothing saved
  SRC_SAVED,         // loaded from / identical to the saved file
  SRC_UNSAVED,       // changed with `map try`, not saved yet (lost on reset)
};

// Loads the saved map if there is a valid one. `before_change` runs right before the live
// map is replaced, so the caller can release every key it holds.
void begin(void (*before_change)());

// Stable pointer to the live map (BTN_COUNT entries); hand it to rc::Engine once.
const rc::ButtonConfig* table();

// Replace the live map with a hex record (see keymap.h). RAM only.
// Returns nullptr on success, else a reason; *bad_button names the offending button.
const char* try_hex(const char* hex, rc::Button* bad_button);

const char* save();   // write the live map to flash; nullptr on success
const char* reset();  // delete the saved map and go back to config.h; nullptr on success

Source source();
const char* source_name(Source s);

}  // namespace kmstore
