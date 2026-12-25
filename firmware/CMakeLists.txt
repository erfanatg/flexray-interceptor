# Builds example_pico.c. Needs the Pico SDK (PICO_SDK_PATH) and arm-none-eabi-gcc:
#   cmake -S firmware -B firmware/build/pico -DPICO_BOARD=pico2_w && cmake --build firmware/build/pico
# Add -DPICO_NO_PICOTOOL=1 to get only the .elf file, without picotool.
# Add -DSC_LISTEN_ONLY=ON for a build that can never request a relay. Do not use CMAKE_C_FLAGS for it: that
# replaces the processor flags of the SDK.
cmake_minimum_required(VERSION 3.13)
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(safety_core_example C CXX ASM)
pico_sdk_init()
option(SC_LISTEN_ONLY "The core can never request a relay or allow transmitting" OFF)

add_executable(example_pico example_pico.c safety_core.c)
target_compile_options(example_pico PRIVATE -Wall -Wextra)
if(SC_LISTEN_ONLY)
    target_compile_definitions(example_pico PRIVATE SC_LISTEN_ONLY)
endif()
target_link_libraries(example_pico pico_stdlib pico_multicore hardware_adc hardware_powman hardware_watchdog)
pico_enable_stdio_uart(example_pico 0) # GPIO 0 is the CAN transmitter
pico_enable_stdio_usb(example_pico 0)
pico_add_extra_outputs(example_pico)
