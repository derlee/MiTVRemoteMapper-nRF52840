// usb_out.cpp -- see usb_out.h
#include "usb_out.h"

#include <Adafruit_TinyUSB.h>
#include <Arduino.h>

#include "config.h"

namespace usbout {

enum { RID_KEYBOARD = 1, RID_CONSUMER = 2, RID_SYSTEM = 3 };

// One HID interface, three top-level collections. All three are standard usages that
// Windows handles with its inbox drivers -- nothing to install on the PC.
static uint8_t const kReportDesc[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(RID_KEYBOARD)),
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(RID_CONSUMER)),
    TUD_HID_REPORT_DESC_SYSTEM_CONTROL(HID_REPORT_ID(RID_SYSTEM)),
};

static Adafruit_USBD_HID g_hid;
static bool g_was_mounted = false;

void begin() {
  if (!TinyUSBDevice.isInitialized()) TinyUSBDevice.begin(0);

  TinyUSBDevice.setManufacturerDescriptor(RC_USB_MANUFACTURER);
  TinyUSBDevice.setProductDescriptor(RC_USB_PRODUCT);

  g_hid.setPollInterval(2);
  g_hid.setReportDescriptor(kReportDesc, sizeof(kReportDesc));
  g_hid.setStringDescriptor("RC003 Bridge Keys");
  g_hid.begin();

  // The core enumerates CDC before setup(); re-enumerate so Windows sees the HID interface.
  if (TinyUSBDevice.mounted()) {
    TinyUSBDevice.detach();
    delay(10);
    TinyUSBDevice.attach();
  }
}

TaskResult task(rc::HidOut& out) {
  const bool m = TinyUSBDevice.mounted();
  TaskResult res = USB_IDLE;
  if (m && !g_was_mounted) res = USB_REMOUNTED;
  g_was_mounted = m;
  if (!m || TinyUSBDevice.suspended()) return res;

  rc::HidReport r;
  while (out.peek(&r)) {
    if (!g_hid.ready()) break;  // one report in flight at a time
    uint8_t rid = RID_KEYBOARD;
    if (r.kind == rc::RPT_CONSUMER) rid = RID_CONSUMER;
    if (r.kind == rc::RPT_SYSTEM) rid = RID_SYSTEM;
    if (!g_hid.sendReport(rid, r.data, r.len)) break;
    out.pop();
  }
  return res;
}

bool mounted() { return TinyUSBDevice.mounted(); }
bool suspended() { return TinyUSBDevice.suspended(); }

bool wake() {
  if (!TinyUSBDevice.suspended()) return false;
  return TinyUSBDevice.remoteWakeup();
}

}  // namespace usbout
