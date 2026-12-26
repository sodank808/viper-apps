# gnuboy/ is the Game Boy core (gnuboy, by Laguna and Gilgamesh, as ported to
# the ESP32; Viper's changes are marked "Viper:" or described in ../README.md),
# gameboy.cpp the glue around it, gb_link_cable.cpp the link cable, main.cpp
# the app.
idf_component_register(SRC_DIRS "." "gnuboy/src"
                       INCLUDE_DIRS "." "gnuboy/include")

# The core is speed-bound: -O2, after the ELF apps' default -Os so it wins,
# with jump tables back on (ESP-IDF turns them off for code in IRAM; an app
# runs from PSRAM), as the CPU's opcode switch wants (cpu.c and lcd.c ask for
# -O3 themselves). The app around it stays at -Os. The warnings are the
# core's own, left as upstream has them.
file(GLOB core_srcs ${CMAKE_CURRENT_SOURCE_DIR}/gnuboy/src/*.c)
set_source_files_properties(${core_srcs} PROPERTIES COMPILE_OPTIONS
    "-O2;-fjump-tables;-ftree-switch-conversion")
target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-misleading-indentation
    -Wno-implicit-fallthrough
    -Wno-unused-function
    -Wno-unused-variable
    -Wno-unused-but-set-variable
    -Wno-error
    $<$<COMPILE_LANGUAGE:C>:-Wno-discarded-qualifiers>)
