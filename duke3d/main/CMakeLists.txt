# engine/ is the Build engine and game/ the Duke Nukem 3D game, both from
# Chocolate Duke3D by way of jkirsons' ESP32 port; audiolib/ is the Apogee
# Sound System's mixer; music/ is Chocolate Doom's OPL music player, as
# Viper's Doom has it. The rest is the app around them. See ../README.md.
idf_component_register(SRC_DIRS "." "engine" "game" "audiolib" "music"
                       INCLUDE_DIRS "." "engine" "game" "audiolib" "music")

# The engine is speed-bound (the renderer's inner loops), so it's built for
# speed over the ELF apps' default -Os; this comes after it, so it wins.
target_compile_options(${COMPONENT_LIB} PRIVATE
    -O2
    -DNDEBUG # the engine's asserts; the firmware doesn't export __assert_func
    $<$<COMPILE_LANGUAGE:C>:-std=gnu17>)

# The engine's warnings are upstream's, left as it has them. It mixes pointers
# and integers as 1996 compilers allowed, which GCC 14 makes errors; these
# keep them warnings (silenced by -w), as the ESP32 port's older GCC had them.
set(engine_options
    -w -Wno-error=int-conversion -Wno-error=incompatible-pointer-types
    -Wno-error=implicit-function-declaration -Wno-error=implicit-int
    -Wno-error=return-mismatch
    # First in every file: the names' prefix, the C library calls routed to
    # the app, the tracked malloc() (engine/duke_prefix.h)
    -include duke_prefix.h)
# The ESP32 port was written for ESP-IDF 3, where int32_t was int; ESP-IDF 5
# makes it long (the same size), and the code declares the same function with
# both. newlib takes int32_t's type from __INT32_TYPE__, so the engine's own
# files get int again. Only these files: the app's code and the SDK keep
# ESP-IDF's types, and calls between them are the same either way.
if(CMAKE_C_COMPILER MATCHES "xtensa|riscv32-esp")
    list(APPEND engine_options -U__INT32_TYPE__ -D__INT32_TYPE__=int)
endif()
# (The music player too: dbopl works out every sample)
file(GLOB engine_srcs ${CMAKE_CURRENT_SOURCE_DIR}/engine/*.c ${CMAKE_CURRENT_SOURCE_DIR}/music/*.c)
set_source_files_properties(${engine_srcs} PROPERTIES COMPILE_OPTIONS "${engine_options}")
# The game's logic and the sound mixer run 30 times a second, not for every
# pixel: built for size (-Os, after -O2 above, so it wins), they leave the
# PSRAM the app's image takes room for the system (DESIGN.md, "Memory budget")
file(GLOB game_srcs ${CMAKE_CURRENT_SOURCE_DIR}/game/*.c ${CMAKE_CURRENT_SOURCE_DIR}/audiolib/*.c)
set_source_files_properties(${game_srcs} PROPERTIES COMPILE_OPTIONS "${engine_options};-Os")
# The sound mixer works in float (the S3's FPU; double is software), so its
# constants are float too
file(GLOB audiolib_srcs ${CMAKE_CURRENT_SOURCE_DIR}/audiolib/*.c)
set_source_files_properties(${audiolib_srcs} PROPERTIES COMPILE_OPTIONS
                            "${engine_options};-Os;-fsingle-precision-constant")
