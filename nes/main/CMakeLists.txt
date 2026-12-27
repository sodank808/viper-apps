# nofrendo/ is the NES core (Matthew Conte's nofrendo, from esp-box-emu's
# port; Viper's changes are marked "Viper:" or described in ../README.md),
# nes.cpp, video_audio.cpp, nes_memory.c and osd.c the glue around it,
# nes_netplay.cpp and nes_emu_netplay.cpp link play, main.cpp the app.
idf_component_register(SRC_DIRS "." "nofrendo" "nofrendo/cpu" "nofrendo/libsnss" "nofrendo/nes"
                                "nofrendo/sndhrdw" "nofrendo/mappers"
                       INCLUDE_DIRS "." "nofrendo" "nofrendo/cpu" "nofrendo/libsnss" "nofrendo/nes" "nofrendo/sndhrdw")

# The core is speed-bound: -O2, after the ELF apps' default -Os so it wins,
# with jump tables back on (ESP-IDF turns them off for code in IRAM; an app
# runs from PSRAM), as the 6502's opcode switch wants. The app around it
# stays at -Os. The warnings are the core's own, left as upstream has them.
file(GLOB_RECURSE core_srcs ${CMAKE_CURRENT_SOURCE_DIR}/nofrendo/*.c)
set_source_files_properties(${core_srcs} PROPERTIES COMPILE_OPTIONS
    "-O2;-fjump-tables;-ftree-switch-conversion")
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-char-subscripts
    -Wno-attributes
    -Wno-implicit-fallthrough
    -Wno-unused-function
    -Wno-unused-variable
    -Wno-unused-but-set-variable
    -Wno-error
    $<$<COMPILE_LANGUAGE:C>:-Wno-discarded-qualifiers>)

# The firmware doesn't export abort() to apps: nofrendo's few (out of memory
# at power-on) log first and exit() instead (nes_memory.c)
target_compile_definitions(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:C>:abort=nes_abort>)
