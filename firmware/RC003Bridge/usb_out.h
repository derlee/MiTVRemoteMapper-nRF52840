// usb_out.h -- USB HID device seen by Windows: keyboard + consumer (media) + system control.
#pragma once

#include "keymap.h"

namespace usbout {

enum TaskResult { USB_IDLE = 0, USB_REMOUNTED };

void begin();  // call first in setup(): registers the HID interface before enumeration

// Sends queued reports while the endpoint is free. Returns USB_REMOUNTED once each time
// the host (re)configures the device, so the caller can drop stale key state.
TaskResult task(rc::HidOut& out);

bool mounted();
bool suspended();
bool wake();  // remote wake-up; true if the request was sent

}  // namespace usbout
