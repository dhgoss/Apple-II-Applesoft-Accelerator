# Applesoft Accelerator R24.43.8

Current firmware source for the RP2350 (Raspberry Pi Pico 2 / A2Pico2Lite).
The firmware source and build configuration are unchanged from R24.43.8.

## Build

Install the Pico SDK (the original build used 2.3.1), ARM embedded GCC,
CMake, Ninja and Python 3. Set `PICO_SDK_PATH` to your Pico SDK directory.

### Windows

Run `BUILD_R24_43_8_WINDOWS.bat` in the configured Pico SDK environment.
The result is `build_r24438/AppleSoftAccel.uf2`.

### Manual CMake build (Windows or Linux)

From the project directory:

```sh
cmake -S . -B build -G Ninja -DPICO_BOARD=pico2 -DACCEL_USE_PREBUILT_FIRMWARE_ROM=ON
cmake --build build --parallel
```

Output: `build/AppleSoftAccel.uf2`. The included Python converter generates
the UF2 without downloading picotool.

The bundled `firmware/firmware_r24_43_4_prebuilt.rom` is the unchanged
slot ROM used by R24.43.8. It is required by the prebuilt-ROM option and is
not an older accelerator firmware version. To rebuild the slot ROM from its
included assembly source instead, install cc65 (cl65 on PATH) and set
`-DACCEL_USE_PREBUILT_FIRMWARE_ROM=OFF`. The generic Linux and PowerShell
build scripts use this source-ROM build path.

The A2Pico interface is vendored under `vendor/a2pico/` with its original
copyright and MIT license notices intact.
