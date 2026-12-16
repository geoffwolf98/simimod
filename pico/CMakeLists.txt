# simimod firmware for the PicoCalc (Raspberry Pi Pico 2 / 2 W)
#
#   export PICO_SDK_PATH=~/CLAUDE/pico/sdk-pico      (version 2.x)
#   cmake -S pico -B build-pico -DPICO_BOARD=pico2_w
#   make -C build-pico -j
#
# makes build-pico/simimod.uf2
cmake_minimum_required(VERSION 3.13)
# Pico 2 W: FTP mode needs its Wi-Fi chip
if(NOT DEFINED PICO_BOARD)
	set(PICO_BOARD pico2_w)
endif()
include(pico_sdk_import.cmake)
project(simimod C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()

set(TOP ${CMAKE_CURRENT_LIST_DIR}/..)
include_directories(${TOP}/src ${TOP}/fonts ${TOP}/third_party/micromod ${TOP}/third_party/csid ${TOP}/third_party/fatfs ${TOP}/third_party/tsf ${TOP}/third_party/libxmp-lite/include ${TOP}/third_party/dr_libs ${TOP}/third_party/tjpgd ${CMAKE_CURRENT_LIST_DIR})

# libxmp-lite (S3M, XM, IT): the lite-*.c files each include one source
file(GLOB XMP_SRC ${TOP}/third_party/libxmp-lite/src/lite/lite-*.c)


add_executable(simimod
	main.c audio.c lcd.c kbd.c sd.c diskio_sd.c ftp_net.c ${TOP}/src/ftpd.c
	sfflash.c ${TOP}/src/midiplay.c ${TOP}/src/basicfont.c
	edit.c ${TOP}/src/modedit.c
	${TOP}/src/store.c ${TOP}/src/lencache.c
	${TOP}/third_party/fatfs/ff.c ${TOP}/third_party/fatfs/ffsystem.c ${TOP}/third_party/fatfs/ffunicode.c
	${TOP}/src/tone.c ${TOP}/src/modplay.c ${TOP}/third_party/micromod/micromod.c
	${TOP}/src/sidplay.c ${TOP}/third_party/csid/csid.c ${TOP}/src/md5.c ${TOP}/src/songlen.c
	${TOP}/src/font.c ${TOP}/src/inflate.c ${TOP}/src/gfx.c
	${TOP}/src/xmplay.c ${TOP}/src/xmstore.c ${TOP}/src/psstore.c ${XMP_SRC}
	${TOP}/src/strmplay.c ${TOP}/src/drlibs.c ${TOP}/src/cover.c ${TOP}/third_party/tjpgd/tjpgd.c ${CMAKE_CURRENT_LIST_DIR}/strmio.c ${CMAKE_CURRENT_LIST_DIR}/psram.c
	${TOP}/src/overlay.c ${TOP}/src/present.c ${TOP}/fonts/fonts.c)
target_compile_definitions(simimod PRIVATE PICO_STACK_SIZE=0x1000 PICO_CORE1_STACK_SIZE=0x1000 PICO_MALLOC_PANIC=0 LIBXMP_STATIC)
# core 0's stack is 4 KB (all of SCRATCH_Y): libxmp's loaders run on a bigger one (main.c)
target_link_libraries(simimod pico_stdlib pico_multicore pico_flash pico_cyw43_arch_lwip_poll hardware_spi hardware_pio hardware_i2c hardware_pwm
	hardware_dma hardware_watchdog)
# Bluetooth headphones (A2DP, BTstack): on by default; -DSIMIMOD_BLUETOOTH=OFF leaves it out
option(SIMIMOD_BLUETOOTH "Bluetooth headphones (BTstack A2DP source)" ON)
if(SIMIMOD_BLUETOOTH)
	target_sources(simimod PRIVATE bt.c)
	target_compile_definitions(simimod PRIVATE SIMIMOD_BT=1)
	target_link_libraries(simimod pico_btstack_base pico_btstack_classic pico_btstack_sbc_encoder
		pico_btstack_run_loop_async_context pico_btstack_hci_transport_cyw43)
	set_source_files_properties(bt.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
endif()
pico_enable_stdio_usb(simimod 0)
pico_enable_stdio_uart(simimod 0)
pico_add_extra_outputs(simimod)
set_source_files_properties(main.c audio.c ${TOP}/src/tone.c ${TOP}/src/modplay.c ${TOP}/src/sidplay.c ${TOP}/src/md5.c ${TOP}/src/songlen.c ${TOP}/src/store.c ${TOP}/src/lencache.c edit.c ${TOP}/src/modedit.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
# cSID: float maths in single precision (the FPU), its own style of C
set_source_files_properties(${TOP}/third_party/csid/csid.c PROPERTIES COMPILE_OPTIONS "-fsingle-precision-constant;-w")
# TinySoundFont (inside midiplay.c): its own style of C
set_source_files_properties(${TOP}/src/midiplay.c PROPERTIES COMPILE_OPTIONS "-w")
# libxmp-lite: its own style of C
set_source_files_properties(${XMP_SRC} PROPERTIES COMPILE_DEFINITIONS "LIBXMP_CORE_PLAYER;SIMIMOD_PICO" COMPILE_OPTIONS "-w")
set_source_files_properties(${TOP}/src/xmplay.c ${TOP}/src/strmplay.c PROPERTIES COMPILE_DEFINITIONS "SIMIMOD_PICO")
# dr_wav, dr_flac, dr_mp3: their own style; single precision for the FPU
set_source_files_properties(${TOP}/src/drlibs.c PROPERTIES COMPILE_OPTIONS "-w;-fsingle-precision-constant;-O2")
pico_generate_pio_header(simimod ${CMAKE_CURRENT_LIST_DIR}/psram.pio)
set_source_files_properties(${TOP}/third_party/tjpgd/tjpgd.c PROPERTIES COMPILE_OPTIONS "-w")
