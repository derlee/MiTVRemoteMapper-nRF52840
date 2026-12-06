# RC003 Bridge

Firmware for an **nRF52840 "Pro Micro" (SuperMini)** board that makes **all 13 buttons** of the
**Xiaomi Bluetooth Remote 2 Pro (RC003)**, and of the Remote 2 (RC001), work on Windows.
No app, driver, injection or admin rights are needed on the PC.

```
 Xiaomi remote ──Bluetooth LE──▶ nRF52840 bridge ──USB──▶ Windows
 (HID over GATT)                 pairs like a TV          sees a normal USB keyboard
                                 translates buttons        + media keys
```

When the remote is paired with Windows directly, Windows' keyboard driver discards
**Back (0xF1), Vol+ (0x80) and Vol− (0x81)**. The bridge pairs with the remote itself and
re-sends every button as a standard key or media key that Windows understands.

> **Status:** v0.2.2 compiles cleanly (Adafruit nRF52 core 1.7.0, zero warnings) and the
> button logic and button-map format pass 184 host-side unit checks. It has **not yet been run on real
> hardware**: please do the first-run check in [Troubleshooting](#troubleshooting).

---

## What you need

* An nRF52840 **SuperMini / "Pro Micro"** (nice!nano-compatible) board with the UF2 bootloader.
  Double-tap RST and open `INFO_UF2.TXT` on the drive that appears. It should say
  `SoftDevice: S140 6.1.1`. That is the same board OpenPuck uses.
  An Adafruit Feather nRF52840 also works.
* A USB-C data cable.
* The remote. **Remove it from Windows' Bluetooth settings first**, otherwise it keeps
  reconnecting to the PC instead of the bridge.

## 1. Flash

**From the browser (Chrome / Edge):** open
<https://derlee.github.io/MiTVRemoteMapper-nRF52840/web-flasher/> (once GitHub Pages is
enabled for this repository), or serve `web-flasher/index.html` yourself from `http://localhost`.
Click **Connect and flash** and
pick the board. The page resets the board into its bootloader, writes the firmware and
confirms it started. Later updates work the same way, with no RST shorting needed. See
[web-flasher/README.md](web-flasher/README.md).

**Drag and drop:**

1. Connect the board, then **short RST to GND twice quickly**. A USB drive appears
   (`NICENANO`, `NRF52BOOT` or similar).
2. Copy `dist/RC003Bridge-0.2.2.uf2` onto that drive. The board reboots by itself.

Either way, Windows then installs "Xiaomi Remote Bridge" (keyboard + consumer control + a
COM port). Nothing needs to be installed by hand.

`dist/` also has the `.hex` and the Arduino DFU package (`-dfu.zip`, for
`adafruit-nrfutil dfu serial` or the web flasher), with SHA-256 sums in `SHA256SUMS.txt`.

## 2. Pair the remote

1. The LED **blinks fast**: the bridge is waiting for a remote. It goes dark after 10 s
   (see [LED](#led)), but the bridge keeps waiting; tap RST to see it blink again.
2. Hold **Home + Menu** on the remote for about 5 seconds. The remote shows no light or
   sound while it does this; that is normal.
3. When the LED **stops blinking**, it's paired. Press any button and the LED flashes.

The bond is stored on the board. After that the remote reconnects on its own when you press
a button. The first press after the remote has been asleep is sometimes lost while it wakes.

**Pairing again** (a new remote, or after the remote was paired with a TV): tap RST once
(or unplug and replug), which opens pairing for 60 s, then hold Home + Menu. Pairing a new
remote replaces the old one.

## 3. Default buttons

| Button | Sends | Notes |
|---|---|---|
| Up / Down / Left / Right | Arrow keys | hold to auto-repeat |
| OK | Enter | |
| **Back** | Browser/App **Back** (AC Back) | dropped by Windows when paired directly |
| Home | Win + D (show desktop) | |
| Menu | Context-menu key | |
| TV | Play / Pause | |
| **Vol + / Vol −** | System volume | dropped by Windows when paired directly |
| Mic | Win + H (Windows voice typing, uses the PC's microphone) | |
| Power | tap: **Mute** · hold 1.5 s: **Sleep** | |

Because Windows sees a real USB keyboard, the keys also work in elevated windows, UAC
prompts and the lock screen, where software key-injection can't reach. When the PC is
asleep, any button wakes it. That button press is consumed, so OK doesn't also press Enter.

## 4. Change the buttons

**From the browser, with no reflashing (firmware 0.2.0 or later):** open the web flasher,
click **Connect and read map** under *Button mapping*, and pick the board. Each button gets
a press action and an optional hold action: a key or shortcut (pick one from the list, set
it with the Ctrl / Shift / Alt / Win buttons, or click **Record** and press it), a media
or browser key, or Sleep / Power off.

* **Try on board** switches to the new map at once, so you can test it with the remote.
  It is gone after a restart.
* **Save to board** stores it in the board's flash, next to the paired remote. It survives
  restarts and unplugging, and it sits outside the firmware area, so a firmware update
  keeps it too. **Reset to defaults** deletes it.
* **Export / Import** save a map to a `.json` file and load it again.

A board still on 0.1.0 has to be flashed with 0.2.0 or later once; the page tells you.

**In the firmware defaults:** edit the table in `firmware/RC003Bridge/config.h`. These are
the factory defaults, used whenever no map has been saved:

```cpp
/* Back */ {CONSUMER(CC_AC_BACK), KEY(KC_ESC), 600},   // tap: Back, hold 0.6 s: Esc
/* TV   */ {KEY(KC_F13), NO_ACTION, 0},                 // F13, e.g. for an AutoHotkey script
/* Mic  */ {KEY(KC_COMMA, MOD_RALT), NO_ACTION, 0},     // RAlt+, (WeChat IME voice key)
```

* `KEY(code, modifiers)` is a keyboard key; `CONSUMER(usage)` is a media/browser key;
  `SYSTEM(SYS_SLEEP)` sleeps the PC; `NO_ACTION` does nothing.
* With no hold action, the key follows the button (held = held, so auto-repeat works).
* With a hold action, a short press sends the tap action on release and a long press sends
  the hold action (100 to 10000 ms).

Then rebuild and flash. A map saved from the browser still takes precedence until you
reset it.

**Arduino IDE:** add
`https://adafruit.github.io/arduino-board-index/package_adafruit_index.json` under
*Preferences → Additional boards manager URLs*. Install **Adafruit nRF52 1.7.0**, select
**Adafruit Feather nRF52840 Express**, open `firmware/RC003Bridge/RC003Bridge.ino`, and click
**Upload**. The IDE resets the board into its bootloader over the COM port automatically.

**Command line:** `build.ps1` (Windows) or `build.sh` (Linux/macOS) installs the core,
compiles and writes `dist/RC003Bridge.uf2`. `make -C test` runs the unit tests (needs g++).

## LED

| Pattern | Meaning |
|---|---|
| fast blink | pairing open (no remote yet, or within 60 s of power-up/reset) |
| short blip every 3 s | remote paired but asleep or out of range (normal when idle) |
| off, flash on each press | connected |
| double blip every 4 s | connected, remote battery ≤ 15 % |
| triple blip every 1.5 s | the remote no longer accepts the bond, so pair it again |

The LED shows its pattern for 10 s after power-up, and again for 10 s after every change
(pairing opened, remote connected or lost, battery low). Then it goes dark, button flashes
included, until the next change. To see the current state, tap RST. Set
`RC_LED_ON_SECONDS` in `config.h` to change the 10 s, or to `0` to keep the LED showing all
the time.

## Serial console (optional)

Open the board's COM port at 115200 baud (Arduino Serial Monitor, PuTTY, or
`python -m serial.tools.miniterm COMx 115200`). Every button press is logged.

| Command | |
|---|---|
| `status` | connection, paired remote, pairing window, battery, USB state |
| `pair` | open pairing for 60 s |
| `forget` | delete the paired remote |
| `raw on` / `raw off` | print every raw HID report from the remote |
| `keys` | show the button map in use, and whether it is the default or a saved one |
| `map get` / `map try <hex>` / `map save` / `map reset` | read, try, save or reset the button map (used by the web flasher; replies start with `@`) |
| `version` | firmware version and button-map format, for the web flasher |
| `led high` / `led low` / `led auto` | hold the LED pins high or low to test the LED, then back to normal; `status` shows what the LED is doing |
| `dfu` | reboot into the UF2 bootloader for an update |
| `reboot` | restart |

## Security

* **Nothing runs on the PC.** No software, driver, admin rights, scheduled task or registry
  change. Windows only sees standard HID usages handled by its inbox drivers.
* **One bonded remote.** Pairing is only possible while the pairing window is open: before
  the first remote is paired, for 60 s after a reset or replug, or after `pair`. Outside it,
  any device without the stored bond is disconnected immediately. Remotes weaker than
  −80 dBm are ignored while pairing.
* **No raw key pass-through.** Remote codes are translated through the 13-entry button map, so even
  a device that managed to pair could only trigger those 13 configured actions, never type
  arbitrary text.
* **Residual risks:** the remote has no screen or keypad, so pairing is Bluetooth "Just
  Works" (LE Secure Connections), which can't stop an active man-in-the-middle during the
  60 s pairing window. Anyone with physical access can reflash the board, as with any
  development board. The USB identity uses Adafruit's Feather VID/PID (fine for personal
  use; change it in the board settings if you distribute devices).
* **The button map can only be changed over USB** (`map` commands on the serial console,
  which the web flasher uses), never over Bluetooth. Anyone who can send those commands can
  already reflash the board, so this adds no new way in. The board checks every map before
  using it (valid key, media and system codes only; hold times 100 to 10000 ms; CRC-32).
  To fix the map at build time, set `RC_ALLOW_USB_REMAP` to `0` in `config.h`: the
  commands are then refused and a map saved earlier is ignored.

## Troubleshooting

**First run on new hardware:** open the serial console, type `raw on`, and press each
button. Every button should print a `raw[…]` line and a `key: … down/up` line. If a button
shows a `raw` line but no `key` line, its code is missing from `button_from_usage()` in
`keymap.cpp`. Add it there, or open an issue with the raw bytes.

* **LED keeps blinking fast:** the remote isn't in pairing mode, or it's still paired to
  Windows (remove it there), or it's too far away (move it within 1 m).
* **Triple blip:** the remote was paired with something else since. Tap RST, then hold
  Home + Menu.
* **PC doesn't wake:** Device Manager → *Keyboards* → the bridge's *HID Keyboard Device* →
  *Power Management* → allow it to wake the computer.
* **Power-hold doesn't sleep:** check *Control Panel → Power Options → "When I press the
  sleep button"*.

## Not yet included

* **Voice audio from the remote's microphone.** The Mic button works as a hotkey; the
  remote's own microphone (ADPCM over Google's ATVV service) is planned as a USB-microphone
  feature.
* The remote's battery level is only visible on the serial console (`status`) and through the
  low-battery LED.

## Credits

Button codes, pairing behaviour and the "Report protocol" detail come from
[RemoteMapper-ESP32](https://github.com/cuicui-V5/RemoteMapper-ESP32) (MIT, same idea on an
ESP32-S3) and from [MoteDeck](https://github.com/HZDavy/MoteDeck)'s device profile. Board
choice, LED pin and toolchain follow [OpenPuck](https://github.com/safijari/openpuck). No code
was copied from either project. Built on Adafruit's nRF52 Arduino core (Bluefruit + TinyUSB).

License: MIT.
