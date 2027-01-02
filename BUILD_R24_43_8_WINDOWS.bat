@echo off
setlocal
cd /d "%~dp0"
if not defined PICO_SDK_PATH (
    echo ERROR: PICO_SDK_PATH is not set.
    echo Use the VS Code Pico SDK environment, or set PICO_SDK_PATH to your Pico SDK root.
    pause
    exit /b 1
)
where cmake >nul 2>nul
if errorlevel 1 (
    echo ERROR: cmake not found in PATH.
    pause
    exit /b 1
)
cmake -S . -B build_r24438 -G Ninja -DPICO_BOARD=a2pico2 -DACCEL_USE_PREBUILT_FIRMWARE_ROM=ON
if errorlevel 1 goto fail
cmake --build build_r24438 --parallel
if errorlevel 1 goto fail
if not exist build_r24438\AppleSoftAccel.uf2 goto fail
for %%F in (build_r24438\AppleSoftAccel.uf2) do echo SUCCESS: %%~fF  %%~zF bytes
pause
exit /b 0
:fail
echo ERROR: UF2 build failed. Review the compiler / Pico SDK output above.
pause
exit /b 1
