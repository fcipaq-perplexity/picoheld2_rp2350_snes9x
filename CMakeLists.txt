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
set(sdkVersion 2.2.0)
set(toolchainVersion 13_2_Rel1)
set(picotoolVersion 2.2.0)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
# Custom board for the Pico Held 2 (boards/pico_held_2.h, from the launcher project
# picoheld2_flash_launcher_rp2350)
set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)
set(PICO_BOARD pico_held_2 CACHE STRING "Board type")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(SNES C CXX ASM)

# set(PICO_USE_STACK_GUARDS 1)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1
add_executable(SNES SNES.cpp debug/crash.c debug/romcheck.c)

# Run the SPC700 (sound CPU) on core 1 in parallel with the 65816 on core 0
option(APU_ON_CORE1 "Emulate the SPC700 on core 1" ON)
if (APU_ON_CORE1)
    target_compile_definitions(SNES PRIVATE APU_ON_CORE1=1)
endif()

# Render each batch of lines on both cores
option(RENDER_ON_CORE1 "Split rendering between core 0 and core 1" ON)
if (RENDER_ON_CORE1)
    target_compile_definitions(SNES PRIVATE RENDER_ON_CORE1=1)
endif()

# Statistical profiler: cmake -DSNES_PROFILE=ON ..  (see tools/prof_report.py)
option(SNES_PROFILE "Build with the PC sampling profiler" OFF)
if (SNES_PROFILE)
    target_sources(SNES PRIVATE ${CMAKE_CURRENT_LIST_DIR}/profiler/snes_prof.c)
    target_compile_definitions(SNES PRIVATE SNES_PROFILE=1)
endif()

pico_set_program_name(SNES "SNES")
pico_set_program_version(SNES "0.1")

# decrease stack size of core 1
#pico_set_linker_script(SNES ${CMAKE_CURRENT_LIST_DIR}/memmap_custom.ld)

# Generate PIO header
#pico_generate_pio_header(SNES ${CMAKE_CURRENT_LIST_DIR}/blink.pio)

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(SNES 0)
pico_enable_stdio_usb(SNES 1)

# Add the standard library to the build
target_link_libraries(SNES
        pico_stdlib
        snes9x_rp2350
        emumgr
        picoengine
        pico_fatfs
		sparkfun_pico)

# Add the standard include files to the build
target_include_directories(SNES PRIVATE
  ${CMAKE_CURRENT_LIST_DIR}
  ${CMAKE_CURRENT_LIST_DIR}/.. # for our common lwipopts or any other standard includes, if required
)

# Add any user requested libraries
target_link_libraries(SNES 
        pico_stdlib 
        pico_multicore
        hardware_spi
        hardware_dma
        hardware_pio
        hardware_flash
        hardware_interp
        hardware_clocks
        )

pico_add_extra_outputs(SNES)

add_subdirectory(snes9x)
add_subdirectory(picoengine)
add_subdirectory(sparkfun_pico)
add_subdirectory(pico_fatfs)
add_subdirectory(emumgr)
# Launcher support (copied from picoheld2_flash_launcher_rp2350/app_support):
# power latch before main(), "back to launcher", shared settings file
add_subdirectory(app_support ph2_app_support)
target_link_libraries(SNES ph2_app_support ph2_settings)

target_link_options(SNES PRIVATE -Wl,--print-memory-usage)
target_compile_options(SNES PRIVATE -fstack-usage)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -O3")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O3")
