"""Build test fixtures from the real Arduino build output.

usage: python3 make_fixtures.py <arduino-dfu.zip> <app.uf2> <app.hex> <outdir>
"""
import json
import os
import shutil
import struct
import sys
import zipfile

src_zip, src_uf2, src_hex, out = sys.argv[1:5]
os.makedirs(out, exist_ok=True)

with zipfile.ZipFile(src_zip) as z:
    manifest = json.loads(z.read("manifest.json"))
    app = manifest["manifest"]["application"]
    bin_data = z.read(app["bin_file"])
    dat_data = z.read(app["dat_file"])

shutil.copy(src_zip, f"{out}/app.zip")
shutil.copy(src_uf2, f"{out}/app.uf2")
shutil.copy(src_hex, f"{out}/app.hex")
open(f"{out}/app.bin", "wb").write(bin_data)
open(f"{out}/app.dat", "wb").write(dat_data)


def write_zip(path, files, method=zipfile.ZIP_STORED):
    with zipfile.ZipFile(path, "w", method) as z:
        for name, data in files.items():
            z.writestr(name, data)


base = {"manifest.json": json.dumps(manifest), app["bin_file"]: bin_data, app["dat_file"]: dat_data}
write_zip(f"{out}/app_deflated.zip", base, zipfile.ZIP_DEFLATED)

# Package that also carries a SoftDevice -> must be refused
sd_manifest = json.loads(json.dumps(manifest))
sd_manifest["manifest"]["softdevice"] = {"bin_file": "sd.bin", "dat_file": "sd.dat"}
write_zip(f"{out}/sd_package.zip", {**base, "manifest.json": json.dumps(sd_manifest),
                                     "sd.bin": b"\x00" * 64, "sd.dat": dat_data})

# Init packet whose CRC does not match the image -> must be refused
bad_dat = dat_data[:-2] + struct.pack("<H", (struct.unpack("<H", dat_data[-2:])[0] ^ 0x1234))
write_zip(f"{out}/dat_mismatch.zip", {**base, app["dat_file"]: bad_dat})

# Stored zip with one flipped byte inside the .bin (CRC-32 no longer matches) -> refused
raw = bytearray(open(src_zip, "rb").read())
pos = raw.find(bin_data[1000:1032])
raw[pos + 5] ^= 0xFF
open(f"{out}/bad_crc.zip", "wb").write(bytes(raw))

# UF2 for another chip family -> refused
uf2 = bytearray(open(src_uf2, "rb").read())
for o in range(0, len(uf2), 512):
    struct.pack_into("<I", uf2, o + 28, 0xE48BFF56)  # RP2040
open(f"{out}/wrongfam.uf2", "wb").write(bytes(uf2))

# HEX that starts at 0x1000 (would overwrite the MBR / SoftDevice) -> refused
def hex_record(addr, data, rtype=0):
    rec = [len(data), (addr >> 8) & 0xFF, addr & 0xFF, rtype] + list(data)
    return ":" + "".join(f"{b:02X}" for b in rec) + f"{(-sum(rec)) & 0xFF:02X}"

lines = [hex_record(0x1000 + i, bin_data[i:i + 16]) for i in range(0, 256, 16)]
open(f"{out}/lowbase.hex", "w").write("\n".join(lines + [":00000001FF"]) + "\n")

# Random bytes as .bin (no vector table) -> refused
open(f"{out}/garbage.bin", "wb").write(os.urandom(4096))
print("fixtures written to", out)
