set(PROJECT_NAME AppleSoftAccel)

cmake_minimum_required(VERSION 3.13...3.27)

include(FetchContent)
FetchContent_Declare(a2pico
        GIT_REPOSITORY https://github.com/oliverschmidt/a2pico.git
        GIT_TAG main
        )
FetchContent_MakeAvailable(a2pico)

# A2Pico2Lite uses Raspberry Pi Pico 2 / RP2350.
if(NOT DEFINED PICO_BOARD)
    set(PICO_BOARD pico2 CACHE STRING "Pico SDK board" FORCE)
endif()

# Use either a project-local import file or a normal Pico SDK path.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/pico_sdk_import.cmake")
    include("${CMAKE_CURRENT_LIST_DIR}/pico_sdk_import.cmake")
elseif(DEFINED ENV{PICO_SDK_PATH})
    include("$ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake")
elseif(DEFINED PICO_SDK_PATH)
    include("${PICO_SDK_PATH}/external/pico_sdk_import.cmake")
else()
    message(FATAL_ERROR "Pico SDK not found. Set PICO_SDK_PATH or copy pico_sdk_import.cmake here.")
endif()

project(${PROJECT_NAME} C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Keep the build fully offline/reproducible.  The project includes a tiny
# standards-compliant RP2350 ARM-S BIN->UF2 wrapper, so the SDK does not need
# to fetch picotool during configuration.
set(PICO_NO_PICOTOOL 1 CACHE BOOL "Use project-local UF2 generator" FORCE)

pico_sdk_init()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

if(NOT PICO_RP2350)
    message(FATAL_ERROR "This build targets A2Pico2Lite/Pico 2. Configure with -DPICO_BOARD=pico2.")
endif()

option(ACCEL_USE_PREBUILT_FIRMWARE_ROM "Use the bundled prebuilt Apple II slot ROM" OFF)

if(NOT ACCEL_USE_PREBUILT_FIRMWARE_ROM)
    find_program(CL65_EXECUTABLE cl65)
    if(NOT CL65_EXECUTABLE)
        message(FATAL_ERROR "cl65 not found. Install cc65/add it to PATH, or configure with -DACCEL_USE_PREBUILT_FIRMWARE_ROM=ON.")
    endif()
endif()

add_executable(${PROJECT_NAME})

set(FIRMWARE_ROM "${CMAKE_CURRENT_BINARY_DIR}/firmware.rom")
if(ACCEL_USE_PREBUILT_FIRMWARE_ROM)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/firmware/firmware_r24_43_4_prebuilt.rom"
        "${FIRMWARE_ROM}"
        COPYONLY
    )
else()
    add_custom_command(
        COMMAND "${CL65_EXECUTABLE}" -t apple2 --no-target-lib
                "${CMAKE_CURRENT_SOURCE_DIR}/firmware/slot_stub.s"
                -C "${CMAKE_CURRENT_SOURCE_DIR}/firmware/firmware.cfg"
                -o "${FIRMWARE_ROM}"
        MAIN_DEPENDENCY "${CMAKE_CURRENT_SOURCE_DIR}/firmware/slot_stub.s"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/firmware/firmware.cfg"
        OUTPUT "${FIRMWARE_ROM}"
        VERBATIM
    )
endif()
set_source_files_properties(firmware/incbin.S PROPERTIES OBJECT_DEPENDS "${FIRMWARE_ROM}")

target_sources(${PROJECT_NAME} PRIVATE
    apple_bus/board.c
    apple_bus/mailbox.c
    applesoft/native_commands.c
    applesoft/native_transfer.c
    applesoft/sync.c
    applesoft/basic.c
    applesoft/tokenizer.c
    applesoft/program.c
    applesoft/persistence.c
    applesoft/prodos.c
    applesoft/runtime.c
    applesoft/io.c
    applesoft/shapes.c
    applesoft/fac.c
    applesoft/benchmark.c
    display/text_console.c
    display/hgr.c
    display/lores.c
    firmware/incbin.S
    main.c
)

target_include_directories(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

target_compile_definitions(${PROJECT_NAME} PRIVATE PICO_FLASH_ASSUME_CORE1_SAFE=1)

target_link_libraries(${PROJECT_NAME} PRIVATE
    a2pico
    pico_multicore
    pico_stdlib
    pico_flash
    hardware_flash
    m
)

# The accelerator itself does not use stdio; disabling both avoids needless
# UART/USB dependencies during bring-up.
pico_enable_stdio_uart(${PROJECT_NAME} 0)
pico_enable_stdio_usb(${PROJECT_NAME} 0)

# Produce ELF/BIN/HEX/MAP with the SDK.  PICO_NO_PICOTOOL disables only the
# SDK's UF2 stage; the post-build command below creates the UF2 locally.
pico_add_extra_outputs(${PROJECT_NAME})

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/bin2uf2_rp2350.py"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${PROJECT_NAME}.bin"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${PROJECT_NAME}.uf2"
    COMMENT "Generating RP2350 ARM-S UF2"
    VERBATIM
)
