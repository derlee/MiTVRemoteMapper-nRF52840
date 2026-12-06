# Build RC003 Bridge on Windows with arduino-cli and produce dist\RC003Bridge.uf2
#
#   winget install ArduinoSA.CLI        (or: choco install arduino-cli)
#   winget install Python.Python.3.12   (only needed for the .uf2 conversion step)
#   powershell -ExecutionPolicy Bypass -File .\build.ps1
#
# The Adafruit core ships its own adafruit-nrfutil.exe and ARM compiler on Windows, so
# nothing else is required. Alternatively use the Arduino IDE (see README.md).

$ErrorActionPreference = "Stop"
$fqbn    = "adafruit:nrf52:feather52840"
$core    = "adafruit:nrf52@1.7.0"
$index   = "https://adafruit.github.io/arduino-board-index/package_adafruit_index.json"
$sketch  = Join-Path $PSScriptRoot "firmware\RC003Bridge"
$build   = Join-Path $PSScriptRoot "build"
$dist    = Join-Path $PSScriptRoot "dist"

arduino-cli core update-index --additional-urls $index
arduino-cli core install $core --additional-urls $index
arduino-cli compile -b $fqbn --warnings default --build-path $build $sketch

New-Item -ItemType Directory -Force -Path $dist | Out-Null
$coreDir = Join-Path $env:LOCALAPPDATA "Arduino15\packages\adafruit\hardware\nrf52\1.7.0"
$uf2conv = Join-Path $coreDir "tools\uf2conv\uf2conv.py"
python $uf2conv -f 0xADA52840 -c -o (Join-Path $dist "RC003Bridge.uf2") (Join-Path $build "RC003Bridge.ino.hex")

Write-Host ""
Write-Host "Done: $dist\RC003Bridge.uf2  -- double-tap RST and copy it onto the board's drive."
