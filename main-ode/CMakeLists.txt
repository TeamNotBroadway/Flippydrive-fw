# Link order controls placement of the RAM functions and pooled strings.
add_executable(flippydrive-main-ode
    main.c diskio.c drive_file.c drive_irq.c bypass.c di.c cmd.c ipc.c
    config.c di_init.c log.c qspi.c audio.c adpcm.c ioexp.c
    audio_buffers.c handles.c stream.c dma_irq.c fileapi.c ini.c)
# GCC 14.2 swaps the operands of the loop-end comparison at 0x10081fda
# when partial redundancy elimination runs on the unswitched sample loops.
set_source_files_properties(adpcm.c PROPERTIES COMPILE_OPTIONS "-fno-tree-partial-pre")
# GNU ld 2.43 uses input section IDs to order its flash-to-RAM veneers.
# This disabled TinyUSB class has no code. Omitting its five DWARF sections
# reproduces the section numbering used by the 1.4.6 link (docs/HACKS.md).
set(fd_tinyusb_audio "${PICO_TINYUSB_PATH}/src/class/audio/audio_device.c")
if(NOT EXISTS "${fd_tinyusb_audio}")
    message(FATAL_ERROR "Missing ${fd_tinyusb_audio}. Check the Pico SDK and TinyUSB paths.")
endif()
set_source_files_properties("${fd_tinyusb_audio}" PROPERTIES COMPILE_OPTIONS "-g0")
target_include_directories(flippydrive-main-ode PRIVATE ${CMAKE_SOURCE_DIR}/common)
target_compile_definitions(flippydrive-main-ode PRIVATE FD_VERSION="${FD_VERSION}")
target_link_libraries(flippydrive-main-ode pico_stdlib pico_multicore hardware_pio
    hardware_dma hardware_i2c hardware_flash fd_sysclk fatfs_main_ode)
pico_generate_pio_header(flippydrive-main-ode
    ${CMAKE_SOURCE_DIR}/common/di.pio
    ${CMAKE_SOURCE_DIR}/common/qspi.pio
    ${CMAKE_CURRENT_LIST_DIR}/ai.pio
    ${CMAKE_CURRENT_LIST_DIR}/bypass.pio)
pico_set_linker_script(flippydrive-main-ode ${CMAKE_CURRENT_SOURCE_DIR}/memmap_main_ode.ld)
pico_set_program_name(flippydrive-main-ode flippydrive-main-ode)
pico_set_program_version(flippydrive-main-ode ${FD_VERSION})
pico_enable_stdio_usb(flippydrive-main-ode 1)
pico_enable_stdio_uart(flippydrive-main-ode 0)
pico_add_bin_output(flippydrive-main-ode)
pico_add_map_output(flippydrive-main-ode)
