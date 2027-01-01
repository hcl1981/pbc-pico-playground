# PICO PLAYGROUND -- 20 single-player and 14 two-player games, each in a world of its own, for the PicoBoy Color Plus
#
#   ./build.sh        builds dist/pico-playground.uf2
cmake_minimum_required(VERSION 3.13)

set(PICO_PLATFORM rp2350-arm-s)
set(PICO_BOARD    pico2)

include(pico_sdk_import.cmake)
project(sparkade_worlds C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

file(GLOB GAMES ${CMAKE_CURRENT_LIST_DIR}/src/games/*.c)
add_executable(sparkade_worlds
    src/sp_core.c
    src/sp_gfx.c
    src/sp_snd.c
    src/sp_link.c
    ${GAMES}
    src/pbc/main.c
    src/pbc/display.c
    src/pbc/input.c
    src/pbc/audio.c
    src/pbc/usblink.c
)
target_include_directories(sparkade_worlds PRIVATE src)
target_compile_definitions(sparkade_worlds PRIVATE
    PICO_FLASH_SIZE_BYTES=16777216      # the pico2 board file says 4 MB
    PICO_STACK_SIZE=0x1000              # the stack bank is 4 KB: no big arrays as local variables
    PICO_USE_STACK_GUARDS=1
)
target_compile_options(sparkade_worlds PRIVATE -Wall -Wextra -Wno-unused-parameter -Wdouble-promotion
    -O2 -fno-strict-aliasing -fsingle-precision-constant)
# the drawing is where the time goes
set_source_files_properties(src/sp_gfx.c PROPERTIES COMPILE_FLAGS "-O3")
target_link_libraries(sparkade_worlds
    pico_stdlib pico_unique_id hardware_spi hardware_dma hardware_pwm hardware_gpio hardware_clocks hardware_flash hardware_sync
)
# no serial console: UART0's default pins are the joystick's CENTER and RIGHT
pico_enable_stdio_uart(sparkade_worlds 0)
# USB only as a way in for a new firmware: a serial port that sends the board to
# BOOTSEL when it is opened at 1200 baud (PBC+ Autoflash does that), and picotool's
# reset interface. Nothing is printed.
pico_enable_stdio_usb(sparkade_worlds 1)
target_compile_definitions(sparkade_worlds PRIVATE
    PICO_STDIO_USB_ENABLE_RESET_VIA_BAUD_RATE=1
    PICO_STDIO_USB_ENABLE_RESET_VIA_VENDOR_INTERFACE=1
    PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=0
    USBD_PRODUCT="PICO PLAYGROUND"
)
# panic and failed assertions end on the panel (src/pbc/main.c)
target_link_options(sparkade_worlds PRIVATE -Wl,--wrap=panic -Wl,--wrap=hard_assertion_failure)
pico_add_extra_outputs(sparkade_worlds)
