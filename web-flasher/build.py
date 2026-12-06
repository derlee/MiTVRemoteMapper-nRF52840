"""Build web-flasher/index.html: one self-contained page with the DFU engine, the button-map
codec and the firmware inlined.

usage: python3 build.py [path/to/RC003Bridge-x.y.z-dfu.zip]
       (default: the newest ../dist/RC003Bridge-*-dfu.zip)

The DFU zip is the package the Arduino build writes next to the .hex (adafruit-nrfutil
genpkg). The page needs nothing else at runtime.
"""
import base64
import glob
import hashlib
import json
import os
import re
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))

if len(sys.argv) > 1:
    pkg = sys.argv[1]
else:
    candidates = sorted(glob.glob(os.path.join(HERE, "..", "dist", "RC003Bridge-*-dfu.zip")))
    if not candidates:
        sys.exit("no ../dist/RC003Bridge-*-dfu.zip found; pass the DFU zip path")
    pkg = candidates[-1]

m = re.search(r"RC003Bridge-([0-9][0-9A-Za-z.\-]*)-dfu\.zip$", os.path.basename(pkg))
version = m.group(1) if m else "custom"

with zipfile.ZipFile(pkg) as z:
    manifest = json.loads(z.read("manifest.json"))["manifest"]
    if set(manifest) - {"application", "dfu_version"}:
        sys.exit("refusing to embed a package that is not application-only")
    app = manifest["application"]
    bin_data = z.read(app["bin_file"])
    dat_data = z.read(app["dat_file"])

firmware = {
    "name": f"RC003Bridge-{version}",
    "version": version,
    "bin": base64.b64encode(bin_data).decode(),
    "dat": base64.b64encode(dat_data).decode(),
    "sha256": hashlib.sha256(bin_data).hexdigest(),
}

page = open(os.path.join(HERE, "src", "page.html"), encoding="utf-8").read()
core = open(os.path.join(HERE, "src", "nrf-dfu.js"), encoding="utf-8").read()
keymap = open(os.path.join(HERE, "src", "keymap.js"), encoding="utf-8").read()
for marker in ("/*@@NRF_DFU@@*/", "/*@@KEYMAP@@*/", "/*@@FIRMWARE@@*/"):
    if page.count(marker) != 1:
        sys.exit("template marker missing or duplicated: " + marker)
for name, src in (("nrf-dfu.js", core), ("keymap.js", keymap)):
    if "</script" in src.lower():
        sys.exit(name + " must not contain </script>")

page = page.replace("/*@@NRF_DFU@@*/", core)
page = page.replace("/*@@KEYMAP@@*/", keymap)
page = page.replace("/*@@FIRMWARE@@*/", "const BUNDLED = " + json.dumps(firmware) + ";")

out = os.path.join(HERE, "index.html")
open(out, "w", encoding="utf-8").write(page)
print(f"wrote {out} ({len(page) // 1024} KB) with firmware {version}, "
      f"{len(bin_data)} bytes, sha256 {firmware['sha256'][:16]}...")
