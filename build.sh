#!/usr/bin/env bash
# Build RC003 Bridge on Linux / macOS with arduino-cli and produce dist/RC003Bridge.uf2
#
#   needs: arduino-cli, python3, and `pip install adafruit-nrfutil` (used by the core's recipe)
set -euo pipefail

FQBN="adafruit:nrf52:feather52840"
CORE="adafruit:nrf52@1.7.0"
INDEX="https://adafruit.github.io/arduino-board-index/package_adafruit_index.json"
HERE="$(cd "$(dirname "$0")" && pwd)"
BUILD="$HERE/build"

arduino-cli core update-index --additional-urls "$INDEX"
arduino-cli core install "$CORE" --additional-urls "$INDEX"
arduino-cli compile -b "$FQBN" --warnings default --build-path "$BUILD" "$HERE/firmware/RC003Bridge"

DATA_DIR="$(arduino-cli config get directories.data 2>/dev/null || echo "$HOME/.arduino15")"
UF2CONV="$DATA_DIR/packages/adafruit/hardware/nrf52/1.7.0/tools/uf2conv/uf2conv.py"
mkdir -p "$HERE/dist"
python3 "$UF2CONV" -f 0xADA52840 -c -o "$HERE/dist/RC003Bridge.uf2" "$BUILD/RC003Bridge.ino.hex"

# Optional: run the host-side unit tests (needs g++)
if command -v g++ >/dev/null; then make -C "$HERE/test"; fi

echo
echo "Done: dist/RC003Bridge.uf2 -- double-tap RST and copy it onto the board's drive."
