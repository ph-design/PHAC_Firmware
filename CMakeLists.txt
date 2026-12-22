# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.1.1)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.1.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD pico CACHE STRING "Board type")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(PHAC-Firmware C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

cmake_minimum_required(VERSION 3.13)

add_executable(PHAC-Firmware)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/config.h")
file(STRINGS "config.h" version_line REGEX "^#define FIRMWARE_VERSION ")
string(REGEX MATCH "[0-9]+[.][0-9]+[.][0-9]+[a-zA-Z0-9_]*" firmware_version "${version_line}")
pico_set_program_version(PHAC-Firmware "${firmware_version}")
target_compile_definitions(PHAC-Firmware PRIVATE PICO_STACK_SIZE=4096)
# Add the PIO source file for Project
pico_generate_pio_header(PHAC-Firmware ${CMAKE_CURRENT_LIST_DIR}/modules/rgb/ws2812.pio OUTPUT_DIR ${CMAKE_CURRENT_LIST_DIR}/generated)

target_sources(PHAC-Firmware PUBLIC
        ${CMAKE_CURRENT_LIST_DIR}/main.c
        modules/usb/usb_descriptors.c
        modules/encoder/contact.c
        modules/encoder/knob_board.c
        modules/encoder/knob_output.c
        modules/encoder/knob_verify.c
        modules/encoder/knob_store.c
        modules/encoder/knobs.c
        modules/debounce/debounce.c
        modules/rgb/ws2812.c
        modules/remap/config_store.c
        modules/remap/remap.c
        )

# Make sure TinyUSB can find tusb_config.h
target_include_directories(PHAC-Firmware PUBLIC
        ${CMAKE_CURRENT_LIST_DIR}/modules/usb
        ${CMAKE_CURRENT_LIST_DIR}/modules/rgb
        ${CMAKE_SOURCE_DIR})

# In addition to pico_stdlib required for common PicoSDK functionality, add dependency on tinyusb_device
# for TinyUSB device support and tinyusb_board for the additional board support library used by the example
target_link_libraries(PHAC-Firmware PUBLIC pico_stdlib pico_unique_id tinyusb_device tinyusb_board  hardware_pio hardware_dma)

# Uncomment this line to enable fix for Errata RP2040-E5 (the fix requires use of GPIO 15)
#target_compile_definitions(PHAC-Firmware PUBLIC PICO_RP2040_USB_DEVICE_ENUMERATION_FIX=1)

pico_add_extra_outputs(PHAC-Firmware)
pico_enable_stdio_uart(PHAC-Firmware 0)

# Volatile diagnostic image. Build this target explicitly, without the game firmware.
add_executable(PHAC-Encoder-RAM EXCLUDE_FROM_ALL
        modules/encoder/scope.c
        modules/usb/usb_descriptors.c)
target_include_directories(PHAC-Encoder-RAM PRIVATE modules/usb ${CMAKE_CURRENT_LIST_DIR})
target_link_libraries(PHAC-Encoder-RAM PRIVATE pico_stdlib pico_unique_id pico_multicore
        hardware_pio hardware_watchdog tinyusb_device tinyusb_board)
pico_set_binary_type(PHAC-Encoder-RAM no_flash)
pico_add_extra_outputs(PHAC-Encoder-RAM)

# add url via pico_set_program_url
