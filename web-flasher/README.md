# RC003 Bridge — Web Serial flasher

`index.html` is a single self-contained page that writes the RC003 Bridge firmware to an
nRF52840 board from Chrome or Edge, and changes the board's button map without reflashing. It needs no Arduino IDE, Python, `adafruit-nrfutil` or
drivers. The firmware is embedded in the page, and nothing is fetched or uploaded.

## Use it

Web Serial only works on a secure page, so serve the file instead of double-clicking it:

* **GitHub Pages:** in the repository, open *Settings → Pages*, choose *Deploy from a
  branch*, then `main` and `/ (root)`. Anyone can then flash from
  <https://derlee.github.io/MiTVRemoteMapper-nRF52840/web-flasher/>.
* **Locally:** run `python -m http.server 8000` in this folder and open
  `http://localhost:8000/`.

Then:
1. Plug the board in and click **Connect and flash**.
2. Pick the board's port. The page sends the standard 1200-baud reset into the bootloader.
3. If Chrome can't see the bootloader port automatically, it asks you to select it once.
4. The page writes the firmware, waits while the bootloader verifies and installs it, and
   confirms the board came back.

It also accepts your own `.zip` DFU package, `.uf2`, `.hex` or `.bin`. It can save the
current firmware as a `.uf2` for drag-and-drop, and it has a serial console with quick
buttons for `status`, `pair`, `raw on` and the other commands.

**Button mapping** (firmware 0.2.0+): click **Connect and read map**, change any button's
press and hold actions, then **Try on board** (live until the board restarts) or **Save to
board** (kept in its flash). **Reset to defaults** goes back to the map in `config.h`, and
**Export / Import** save and load maps as `.json`. On a board with older firmware the
page asks you to flash once first.

## How it works

`src/nrf-dfu.js` implements the protocol that `adafruit-nrfutil dfu serial` speaks to
Adafruit's nRF52 bootloader: Nordic SDK 11 legacy DFU in SLIP-framed HCI packets, with
START → erase wait → INIT (14-byte init packet, CRC16) → 512-byte DATA packets → STOP.

It differs from `adafruit-nrfutil` in two ways:
* It checks every ACK number.
* It resends a packet whose ACK is lost. The bootloader's `hci_transport.c` discards
  duplicate sequence numbers, so a resend is always safe.

Safety checks before anything is written:
* Application images only. Packages that touch the SoftDevice or bootloader are refused.
* The image must start at `0x26000` (S140 6.1.1 layout), fit the 815,104-byte application
  area, and begin with a valid Cortex-M vector table.
* UF2 files must carry the nRF52840 family ID. ZIP entries must pass their CRC-32, and an
  included `.dat` must match the image's CRC16.
* The bootloader checks the device type (0x0052), the SoftDevice requirement (0x00B6) and
  the CRC16 again before it runs the new firmware.

### Button-map protocol

`src/keymap.js` encodes the 142-byte record from `firmware/RC003Bridge/keymap.h` (magic,
format version, 13 × {press, hold, hold time}, CRC-32) and applies the same checks as the
firmware. Over the console port, at 115200 baud, one line each:

| Page sends | Board answers |
|---|---|
| `version` | `@ver 0.2.1 map1` (` locked` when built with `RC_ALLOW_USB_REMAP 0`) |
| `map get` | `@map <284 hex digits> <defaults\|saved\|unsaved>` |
| `map try <284 hex digits>` | `@ok try <source>`, or `@err [<button>: ]<reason>` |
| `map save` / `map reset` | `@ok save` / `@ok reset`, or `@err <reason>` |

Firmware 0.1.0 answers `Unknown command: version`, which the page reads as "flash once".

## Rebuild

After a firmware build has written `../dist/RC003Bridge-<version>-dfu.zip`:

```
python3 build.py            # -> index.html with that firmware embedded
```

## Tests

```
# fixtures from a real build (DFU zip, UF2, HEX) + adafruit-nrfutil reference stream
python3 test/make_fixtures.py ../dist/RC003Bridge-0.2.1-dfu.zip ../dist/RC003Bridge-0.2.1.uf2 ../dist/RC003Bridge-0.2.1.hex /tmp/fx
python3 test/capture_nrfutil.py ../dist/RC003Bridge-0.2.1-dfu.zip /tmp/nrfutil_stream.bin   # pip install adafruit-nrfutil
node test/test_dfu.mjs /tmp/fx /tmp/nrfutil_stream.bin

# button-map record and key tables
node test/test_keymap.mjs

# end-to-end in Chrome with a simulated board (npm i -g playwright)
# CHROME_PATH picks the browser (default /usr/bin/google-chrome; empty: playwright's own)
python3 -m http.server 8765 &  node test/browser_smoke.mjs http://127.0.0.1:8765/index.html /tmp/shots /tmp/fx
```

What the tests cover:
* `test_dfu.mjs` (39 checks): the packet stream is **byte-identical** to what
  `adafruit-nrfutil` sends for the same package (287 packets for 0.2.1); the generated init packet
  equals `genpkg`'s `.dat`; ZIP/UF2/HEX/BIN loading works; hostile and broken files are
  refused. A mock bootloader that follows `hci_transport.c` and `dfu_init.c` receives the
  exact image, even with lost ACKs and corrupted packets injected.
* `test_keymap.mjs` (307 checks): decodes the firmware's default map from the same golden
  record that `test/test_keymap.cpp` checks, so page and firmware agree byte for byte;
  round-trips custom maps and JSON; refuses broken records; validation matches
  `rc::validate_button`; key tables and keyboard recording.
* `browser_smoke.mjs` (90 checks): the full flow in real Chrome. That covers the 1200-baud
  touch, automatic and manual bootloader-port selection, flashing, the "firmware running"
  confirmation, the file picker, `.uf2` export and the console. It also covers the
  button-mapping panel against a simulated 0.2.0 board: read, edit (presets, modifiers,
  Right Alt, Record, hold times, validation), Try, Save, Undo, Reset, Export / Import,
  disconnect, and a 0.1.0 board. All of it runs in light/dark at desktop and phone widths.

Not yet tested against physical hardware.
