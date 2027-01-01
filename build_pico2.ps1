param(
    [string]$BuildDir = "build"
)

$ErrorActionPreference = "Stop"

function Require-Command([string]$Name) {
    if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
        throw "Required command '$Name' was not found in PATH."
    }
}

Require-Command cmake
Require-Command ninja
Require-Command cl65
Require-Command arm-none-eabi-gcc

if (-not $env:PICO_SDK_PATH) {
    throw "PICO_SDK_PATH is not set. Point it at your pico-sdk directory."
}
if (-not (Test-Path (Join-Path $env:PICO_SDK_PATH "external/pico_sdk_import.cmake"))) {
    throw "PICO_SDK_PATH does not look like a Pico SDK checkout: $env:PICO_SDK_PATH"
}

cmake -S . -B $BuildDir -G Ninja -DPICO_BOARD=a2pico2
cmake --build $BuildDir

$Uf2 = Join-Path $BuildDir "AppleSoftAccel.uf2"
if (-not (Test-Path $Uf2)) {
    throw "Build completed but UF2 was not found at $Uf2. Pico SDK 2.3.x also requires picotool for UF2 generation."
}

Write-Host ""
Write-Host "SUCCESS: $Uf2"
Write-Host "For A2Pico2Lite, remove the card from the Apple II before flashing."
