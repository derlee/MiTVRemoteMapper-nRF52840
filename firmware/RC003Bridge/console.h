// console.h -- small text console on the USB serial port (115200 baud, any terminal).
//
//   help            list commands
//   status          connection, bonded remote, pairing window, battery, USB state
//   pair            open the pairing window for 60 s
//   forget          delete the bonded remote (pairing stays open until a remote pairs)
//   raw on|off      print every HID report the remote sends (for new firmware revisions)
//   keys            show the live button map (and whether it is the default or a saved one)
//   version         machine-readable firmware version (for the web flasher)
//   map ...         read / try / save / reset the button map (see console.cpp)
//   dfu             reboot into the UF2 bootloader (drag-and-drop update)
//   reboot          restart the bridge
#pragma once

namespace console {

void task();  // call every loop()

}  // namespace console
