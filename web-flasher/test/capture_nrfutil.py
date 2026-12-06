"""Run adafruit-nrfutil's real serial DFU code against a fake serial port and save
every byte it writes. The JS engine must produce exactly the same stream.

usage: python3 capture_nrfutil.py <dfu-package.zip> <out.bin>
"""
import sys
import time

import nordicsemi.dfu.dfu as dfu_mod
import nordicsemi.dfu.dfu_transport_serial as ts

writes = []


class FakeSerial:
    def __init__(self, port=None, baudrate=None, rtscts=None, timeout=None):
        self._open = True
        self._acks = 0

    def write(self, data):
        writes.append(bytes(data))
        self._acks += 1          # the fake bootloader acknowledges every packet

    def read(self, n):
        if self._acks:
            self._acks -= 1
            return bytes([0xC0, 0x10, 0x00, 0x00, 0xF0, 0xC0])
        return b""

    def setDTR(self, value):
        pass

    def close(self):
        self._open = False

    def isOpen(self):
        return self._open


ts.Serial = FakeSerial
ts.time.sleep = lambda s: None
dfu_mod.sleep = lambda s: None

transport = ts.DfuTransportSerial("FAKE", 115200, False, single_bank=True, touch=0)
dfu = dfu_mod.Dfu(sys.argv[1], dfu_transport=transport)
dfu.dfu_send_images()

with open(sys.argv[2], "wb") as f:
    f.write(b"".join(writes))
print("packets:", len(writes), "bytes:", sum(len(w) for w in writes))
