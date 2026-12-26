# The apps' host simulator tests, for the Viper firmware repo's sim build,
# which includes this file when this repo is checked out at apps_public/.
# The simulator is part of the firmware repo, so these only build and run
# there; this file is ignored anywhere else.
#
# VIPER_PUBLIC_APPS is this folder. The sim already compiles every app here
# (each folder with an info.json) and picks up each app's boot tests by name
# (<app>/tests/test_<app>_boot.cpp). List here what it can't find by name:
#
#   target_sources(viper_sim_app_tests PRIVATE              # unit tests, and
#       ${VIPER_PUBLIC_APPS}/<app>/tests/test_<x>.cpp       # the plain C++
#       ${VIPER_PUBLIC_APPS}/<app>/main/<x>.cpp)            # they test
#   target_include_directories(viper_sim_app_tests PRIVATE ${VIPER_PUBLIC_APPS}/<app>/main)
#   target_include_directories(viper_sim_boot_deps INTERFACE ${VIPER_PUBLIC_APPS}/<app>/main)

# Wolfenstein 3D's app (wolf3d_app.h), whose status its boot tests read
target_include_directories(viper_sim_boot_deps INTERFACE ${VIPER_PUBLIC_APPS}/wolf3d/main)

# NetHack: its data (nhdat), packed for the tests by its own tools from
# nethack/upstream/, and its app and engine headers for its boot tests
set(NETHACK_SIM_DATA ${CMAKE_CURRENT_BINARY_DIR}/nethack_data)
file(GLOB nethack_dat CONFIGURE_DEPENDS ${VIPER_PUBLIC_APPS}/nethack/upstream/dat/*
     ${VIPER_PUBLIC_APPS}/nethack/upstream/util/*)
add_custom_command(OUTPUT ${NETHACK_SIM_DATA}/nhdat
    COMMAND ${VIPER_PUBLIC_APPS}/nethack/tools/make_nhdat.sh ${NETHACK_SIM_DATA}
    DEPENDS ${VIPER_PUBLIC_APPS}/nethack/tools/make_nhdat.sh ${nethack_dat}
    COMMENT "Packing NetHack's data (nhdat)")
# and its tiles (tiles.bin)
file(GLOB nethack_tiles CONFIGURE_DEPENDS ${VIPER_PUBLIC_APPS}/nethack/upstream/win/share/*.txt)
add_custom_command(OUTPUT ${NETHACK_SIM_DATA}/tiles.bin
    COMMAND python3 -I ${VIPER_PUBLIC_APPS}/nethack/tools/make_tiles.py ${NETHACK_SIM_DATA}
    DEPENDS ${VIPER_PUBLIC_APPS}/nethack/tools/make_tiles.py ${nethack_tiles}
            ${VIPER_PUBLIC_APPS}/nethack/main/nethack/src/tile.c
    COMMENT "Packing NetHack's tiles (tiles.bin)")
add_custom_target(nethack_sim_data DEPENDS ${NETHACK_SIM_DATA}/nhdat ${NETHACK_SIM_DATA}/tiles.bin)
add_dependencies(viper_sim_app_boot_tests nethack_sim_data)
target_compile_definitions(viper_sim_app_boot_tests PRIVATE
    VIPER_SIM_NETHACK_DATA="${NETHACK_SIM_DATA}")
target_include_directories(viper_sim_boot_deps INTERFACE ${VIPER_PUBLIC_APPS}/nethack/main)
target_sources(viper_sim_app_tests PRIVATE ${VIPER_PUBLIC_APPS}/nethack/tests/test_nethack_model.cpp
    ${VIPER_PUBLIC_APPS}/nethack/main/nethack_view.cpp
    ${VIPER_PUBLIC_APPS}/nethack/main/nethack_tiles.cpp
    ${VIPER_PUBLIC_APPS}/nethack/main/nethack_first_person.cpp)
add_dependencies(viper_sim_app_tests nethack_sim_data)
target_compile_definitions(viper_sim_app_tests PRIVATE
    VIPER_SIM_NETHACK_DATA="${NETHACK_SIM_DATA}")
target_include_directories(viper_sim_app_tests PRIVATE ${VIPER_PUBLIC_APPS}/nethack/main
    ${VIPER_ROOT}/components/raycast/include)

# Genesis: the machine (genesis_core.cpp and gwenesis) for its unit tests,
# with the test ROMs' facts (smoke_md.h) from the firmware repo's sim/tests
file(GLOB genesis_gwenesis_srcs CONFIGURE_DEPENDS ${VIPER_PUBLIC_APPS}/genesis/main/gwenesis/*.c)
if(VIPER_SIM_SANITIZE AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    # gwenesis reads emulated memory through 16- and 32-bit pointers at any
    # even address, as nofrendo does (the firmware repo's sim/CMakeLists.txt
    # does the same for the copy compiled into the simulator)
    set_source_files_properties(${genesis_gwenesis_srcs} PROPERTIES
        COMPILE_OPTIONS -fno-sanitize=alignment)
endif()
target_sources(viper_sim_app_tests PRIVATE ${VIPER_PUBLIC_APPS}/genesis/tests/test_genesis.cpp
    ${VIPER_PUBLIC_APPS}/genesis/main/genesis_core.cpp ${genesis_gwenesis_srcs})
target_include_directories(viper_sim_app_tests PRIVATE ${VIPER_PUBLIC_APPS}/genesis/main
    ${VIPER_ROOT}/sim/tests/roms/genesis)

# Duke Nukem 3D: its engine, game, audiolib and music player are C in four folders
# (duke3d/main/CMakeLists.txt builds them so for the device): the sim compiles
# them with the same include folders, the header each file includes first
# (duke_prefix.h: the names' prefix, the C library calls routed to the app),
# and the same leniency for the old code's pointer and integer mixing.
set(duke3d_main ${VIPER_PUBLIC_APPS}/duke3d/main)
if(EXISTS ${duke3d_main}/duke_app.cpp AND EXISTS ${VIPER_PUBLIC_APPS}/duke3d/info.json)
    file(GLOB duke3d_vendored CONFIGURE_DEPENDS ${duke3d_main}/engine/*.c ${duke3d_main}/game/*.c
         ${duke3d_main}/audiolib/*.c ${duke3d_main}/music/*.c)
    set_property(SOURCE ${duke3d_vendored} ${duke3d_main}/duke_libc.c TARGET_DIRECTORY system
                 APPEND PROPERTY INCLUDE_DIRECTORIES
                 ${duke3d_main}/engine ${duke3d_main}/game ${duke3d_main}/audiolib
                 ${duke3d_main}/music)
    set_property(SOURCE ${duke3d_vendored} TARGET_DIRECTORY system APPEND PROPERTY COMPILE_OPTIONS
        -std=gnu17 -w -include duke_prefix.h
        -Wno-error=int-conversion -Wno-error=incompatible-pointer-types
        -Wno-error=implicit-function-declaration -Wno-error=implicit-int
        $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-error=incompatible-function-pointer-types>
        # The engine's arithmetic overflows and shifts negative numbers as the
        # 1996 compilers allowed, and draws through pointers it walks before
        # the screen's start (draw.c); the sanitizers would report each
        -fno-sanitize=undefined)
    # Duke's app (duke_app.h), whose status its boot tests read
    target_include_directories(viper_sim_boot_deps INTERFACE ${duke3d_main})
endif()

# NES: the core (nofrendo and its glue) and link play's driver for its unit
# tests, on a host of their own (nes/tests/nes_test_host.hpp), with the test
# ROMs from the firmware repo's sim/tests/roms (make_test_roms.py)
set(nes_main ${VIPER_PUBLIC_APPS}/nes/main)
if(EXISTS ${nes_main}/nes.cpp)
    file(GLOB_RECURSE nes_nofrendo_srcs CONFIGURE_DEPENDS ${nes_main}/nofrendo/*.c)
    set(nes_core_srcs ${nes_nofrendo_srcs} ${nes_main}/nes.cpp ${nes_main}/video_audio.cpp
        ${nes_main}/osd.c ${nes_main}/nes_memory.c ${nes_main}/nes_netplay.cpp
        ${nes_main}/nes_emu_netplay.cpp)
    if(VIPER_SIM_SANITIZE AND CMAKE_BUILD_TYPE STREQUAL "Debug")
        # nofrendo reads 16-bit operands through uint16 pointers on purpose (the
        # firmware repo's sim/CMakeLists.txt does the same for the app's copy)
        set_property(SOURCE ${nes_nofrendo_srcs} APPEND PROPERTY COMPILE_OPTIONS
            -fno-sanitize=alignment)
    endif()
    target_sources(viper_sim_app_tests PRIVATE ${VIPER_PUBLIC_APPS}/nes/tests/test_nes.cpp
        ${VIPER_PUBLIC_APPS}/nes/tests/test_nes_determinism.cpp
        ${VIPER_PUBLIC_APPS}/nes/tests/test_nes_netplay.cpp ${nes_core_srcs})
    target_include_directories(viper_sim_app_tests PRIVATE ${nes_main} ${nes_main}/nofrendo
        ${nes_main}/nofrendo/cpu ${nes_main}/nofrendo/libsnss ${nes_main}/nofrendo/nes
        ${nes_main}/nofrendo/sndhrdw ${VIPER_PUBLIC_APPS}/sdk/include)
endif()

# Game Boy: the core (gnuboy and its glue) and the link cable for their unit
# tests, on a host of their own (gbc/tests/gbc_test_host.hpp), with the test
# ROMs from the firmware repo's sim/tests/roms (make_test_roms.py)
set(gbc_main ${VIPER_PUBLIC_APPS}/gbc/main)
if(EXISTS ${gbc_main}/gameboy.cpp)
    file(GLOB gbc_gnuboy_srcs CONFIGURE_DEPENDS ${gbc_main}/gnuboy/src/*.c)
    target_sources(viper_sim_app_tests PRIVATE ${VIPER_PUBLIC_APPS}/gbc/tests/test_gbc.cpp
        ${VIPER_PUBLIC_APPS}/gbc/tests/test_gb_link_cable.cpp ${gbc_gnuboy_srcs}
        ${gbc_main}/gameboy.cpp ${gbc_main}/gb_link_cable.cpp)
    target_include_directories(viper_sim_app_tests PRIVATE ${gbc_main} ${gbc_main}/gnuboy/include)
    # The touch gamepad test skips on the default board: run it on one with
    # the gamepad, as the firmware repo's boot tests did while the app was
    # built in
    add_test(NAME "The Game Boy app plays with the touch gamepad as M5STACK_TAB5"
             COMMAND viper_sim_app_boot_tests "[touch-gamepad][gbc]")
    set_tests_properties("The Game Boy app plays with the touch gamepad as M5STACK_TAB5" PROPERTIES
                         ENVIRONMENT "VIPER_SIM_BOARD=M5STACK_TAB5" LABELS apps:boot)
endif()
