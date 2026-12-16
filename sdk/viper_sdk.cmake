# The script is to generate ELF for application

# This file's directory. Inside project_elf(), CMAKE_CURRENT_LIST_DIR is the
# calling app's directory, so capture the loader's own location here.
set(ELF_LOADER_DIR "${CMAKE_CURRENT_LIST_DIR}")

# Where the headers, libraries and tools are. This file is also the app SDK's
# viper_sdk.cmake (scripts/export_sdk.py copies it unchanged), whose folder
# has a VERSION file and its own layout; in the viper repo they're found from
# components/elf_loader/.
if(EXISTS "${ELF_LOADER_DIR}/VERSION")
    set(VIPER_SDK_INCLUDE_DIR "${ELF_LOADER_DIR}/include")
    set(VIPER_SDK_LIBS_DIR "${ELF_LOADER_DIR}/libs")
    set(VIPER_SDK_LVGL_DIR "${ELF_LOADER_DIR}/lvgl")
    set(VIPER_SDK_TOOL_DIR "${ELF_LOADER_DIR}/tools")
    # Apps link against the firmware's C++ runtime by mangled name
    # (exports/cxx.txt), so they must use the firmware's compiler: the same
    # ESP-IDF major.minor.
    file(STRINGS "${ELF_LOADER_DIR}/VERSION" _viper_sdk_idf REGEX "^esp-idf ")
    string(REGEX REPLACE "^esp-idf +" "" _viper_sdk_idf "${_viper_sdk_idf}")
    if(DEFINED IDF_VERSION_MAJOR AND
       NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}" STREQUAL "${_viper_sdk_idf}")
        message(FATAL_ERROR "This Viper SDK needs ESP-IDF ${_viper_sdk_idf}, "
            "not ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}: apps use the firmware's C++ runtime "
            "and must be built with the same compiler")
    endif()
else()
    set(VIPER_SDK_INCLUDE_DIR "${ELF_LOADER_DIR}/sdk/include")
    set(VIPER_SDK_LIBS_DIR "${ELF_LOADER_DIR}/..")
    set(VIPER_SDK_LVGL_DIR "${ELF_LOADER_DIR}/../../third_party/lvgl")
    set(VIPER_SDK_TOOL_DIR "${ELF_LOADER_DIR}/tool")
endif()

# Trick to temporarily redefine project(). When functions are overridden in CMake, the originals can still be accessed
# using an underscore prefixed function of the same name. The following lines make sure that project  calls
# the original project(). See https://cmake.org/pipermail/cmake/2015-October/061751.html.
function(project_elf)
endfunction()

function(_project_elf)
endfunction()

# The compile and link flags, strip flags and checker every app build uses.
# Sets cflags, strip_flags, CMAKE_LINKER, MODULE_CHECK_LD, python and
# check_app_elf in the calling scope; a macro, so project_elf() and
# project_elfs() share them.
macro(_viper_elf_setup)
    # Enable these options to remove unused symbols and reduce linked objects
    # -fPIC: Generate position-independent code (required for dynamic loading)
    #        This ensures code uses GOT (Global Offset Table) for accessing
    #        global data and strings, making it relocatable.
    set(cflags -nostartfiles
               -nostdlib
               -fPIC
               -shared
               -e app_main
               -fdata-sections
               -ffunction-sections
               -Wl,--gc-sections
               -fvisibility=hidden)

    # Don't let the linker relax long calls into direct PC-relative calls.
    # The loader copies .shared_iram away from .text, into shared memory, so a
    # direct call8 between the two (which only works where they're adjacent in
    # the file) jumps into whatever follows .text. Long calls go through a
    # literal the loader relocates.
    list(APPEND cflags -Wl,--no-relax)

    # Apps run from PSRAM, where the S3's atomic compare-and-swap (S32C1I)
    # doesn't work. Like the firmware (ESP-IDF's
    # CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND), compile atomics into calls
    # to the firmware's __atomic_* functions (exports/cxx.txt) instead. A
    # RISC-V chip's atomics (the A extension) work from PSRAM; the export
    # table still names the __atomic_* calls there (esp_elf_riscv_atomics.c).
    if(CONFIG_IDF_TARGET_ARCH_XTENSA)
        list(APPEND cflags -mdisable-hardware-atomics)
    endif()

    # The app SDK's headers (viper_app.h)
    list(APPEND cflags -I${VIPER_SDK_INCLUDE_DIR})

    # Game libraries the app asked for with set(VIPER_LIBS ...) before
    # project_elf(): platform-free code shared with built-in apps and the sim
    # (docs/plans/game_api_consolidation.md). This adds their include
    # folders; the sim reads the same line (sim/CMakeLists.txt). All but wfc,
    # drum_synth, z80 and ym2151 are header-only: an app using one of those lists its
    # src/ files in its own SRCS (apps/screensavers/circuit/CMakeLists.txt,
    # apps/drum_machine/main/CMakeLists.txt, apps/tmnt/main/CMakeLists.txt),
    # and the sim links the firmware's copy.
    set(viper_known_libs gfx game sfx espgl wfc drum_synth raycast gridpuzzle z80 ym2151 pixelfx wordtile lightmap pathfind)
    foreach(lib IN LISTS VIPER_LIBS)
        if(NOT lib IN_LIST viper_known_libs)
            message(FATAL_ERROR "VIPER_LIBS: unknown library '${lib}' (known: ${viper_known_libs})")
        endif()
        list(APPEND cflags -I${VIPER_SDK_LIBS_DIR}/${lib}/include)
    endforeach()

    # The firmware's LVGL headers, configured like the firmware: LVGL reads its
    # CONFIG_LV_* values from the SDK's viper_lvgl_config.h instead of the
    # app's own sdkconfig.h, which has none. Apps call the firmware's LVGL
    # (exports/lvgl.txt); they don't link their own.
    list(APPEND cflags -I${VIPER_SDK_LVGL_DIR})
    idf_build_set_property(COMPILE_DEFINITIONS
        "LV_CONF_KCONFIG_EXTERNAL_INCLUDE=\"viper_lvgl_config.h\"" APPEND)

    # Linker flags for better PIC support
    # -z relro: Make relocations read-only after loading (helps with PIC)
    # -z now: Resolve all symbols at load time (better for dynamic loading)
    # Note: These flags may not be supported on all toolchains, but are standard ELF
    list(APPEND cflags -Wl,-z,relro
                       -Wl,-z,now)

    # Don't sort the dynamic relocations (-z combreloc, ld's default). The
    # Xtensa linker reserves dynamic relocation slots it may not fill (libgcc's
    # 64-bit division leaves some), and the empty ones (R_XTENSA_NONE) have the
    # same symbol and offset as the two R_XTENSA_RTLD relocations it writes for
    # the PLT. The sort can put an empty slot between those two, and then ld
    # fails with "assertion fail elf32-xtensa.c:3301" when it fills in the PLT
    # (#301). Unsorted, the RTLD pair comes first and the empty slots last.
    # The output has .rela.got and .rela.plt instead of .rela.dyn and
    # .rela.plt; the loader reads every SHT_RELA section, whatever its name.
    list(APPEND cflags -Wl,-z,nocombreloc)

    # RISC-V apps load as one image that keeps the link's layout
    # (esp_elf_load_segment()), so ld's 4 KB page alignment between the code
    # and data segments would be a gap of up to 4 KB in every loaded app.
    # Nothing maps them by page: align them to 16 bytes instead.
    if(CONFIG_IDF_TARGET_ARCH_RISCV)
        list(APPEND cflags -Wl,-z,max-page-size=16
                           -Wl,-z,common-page-size=16)
    endif()

    # Enable this options to remove unnecessary sections in
    list(APPEND cflags -Wl,--strip-all
                       -Wl,--strip-debug
                       -Wl,--strip-discarded)

    list(APPEND cflags -Dmain=app_main)

    # No debug info: the app is linked with --strip-all, so it only filled
    # the build folder (Arcane Blade's 64 MB to 10 MB). The compiler's code
    # is the same; the assembler encodes a few instructions differently
    # (narrow or wide forms, branch relaxation), because -g's .loc lines
    # change where it can make those choices.
    list(APPEND cflags -g0)

    idf_build_set_property(COMPILE_OPTIONS "${cflags}" APPEND)

    # Remove more unused sections
    # NOTE: We preserve .got, .got.plt, and .dynamic as they are needed for
    # proper position-independent code and dynamic symbol resolution.
    # Removing .dynamic can break string access from .dynstr section.
    string(REPLACE "-elf-gcc" "-elf-strip" ${CMAKE_STRIP} ${CMAKE_C_COMPILER})
    set(strip_flags --strip-unneeded
                    --remove-section=.comment
                    --remove-section=.got.loc)
                    # Removed: --remove-section=.dynamic (needed for dynamic linking)
                    # Removed: --remove-section=.got (needed for PIC data access)
                    # Removed: --remove-section=.got.plt (needed for PIC function calls)

    if(CONFIG_IDF_TARGET_ARCH_XTENSA)
        list(APPEND strip_flags --remove-section=.xt.lit
                                --remove-section=.xt.prop
                                --remove-section=.xtensa.info)
    endif()
    # RISC-V's .riscv.attributes stays: a PT_RISCV_ATTRIBUTES segment points
    # at it, and strip removing it rewrote the code segment's address 0x20
    # too high (binutils 2.43), which would shift the whole loaded image

    # Get the linker path (replace gcc with ld)
    string(REPLACE "-gcc" "-ld" CMAKE_LINKER ${CMAKE_C_COMPILER})
    
    # Linker script for the module check below
    set(MODULE_CHECK_LD "${ELF_LOADER_DIR}/module_check.ld")

    # Checks the ELF against the loader's rules (sections, relocation types,
    # exported symbols); see tool/check_app_elf.py
    idf_build_get_property(python PYTHON)
    set(check_app_elf "${VIPER_SDK_TOOL_DIR}/check_app_elf.py")

    # The app links with the compiler driver, which needs the chip's
    # architecture and float ABI to pick the right libgcc. On RISC-V that's
    # -march/-mabi, in the toolchain's flags (a response file in IDF 5.5);
    # the Xtensa compiler is built for its one chip.
    set(_viper_link_arch_flags "")
    set(_viper_libgcc -lgcc)
    if(CONFIG_IDF_TARGET_ARCH_RISCV)
        separate_arguments(_viper_link_arch_flags UNIX_COMMAND "${CMAKE_C_FLAGS}")
        # libgcc, less the members a shared object can't hold: their
        # functions come from the firmware (exports/libgcc.txt)
        execute_process(COMMAND ${CMAKE_C_COMPILER} ${_viper_link_arch_flags}
                                -print-libgcc-file-name
                        OUTPUT_VARIABLE _viper_libgcc_full
                        OUTPUT_STRIP_TRAILING_WHITESPACE
                        RESULT_VARIABLE _viper_libgcc_result)
        if(NOT _viper_libgcc_result EQUAL 0 OR NOT EXISTS "${_viper_libgcc_full}")
            message(FATAL_ERROR "Can't find libgcc for this chip (${_viper_libgcc_full})")
        endif()
        string(REPLACE "-elf-gcc" "-elf-objdump" _viper_objdump ${CMAKE_C_COMPILER})
        string(REPLACE "-elf-gcc" "-elf-ar" _viper_ar ${CMAKE_C_COMPILER})
        string(REPLACE "-elf-gcc" "-elf-nm" _viper_nm ${CMAKE_C_COMPILER})
        set(_viper_libgcc "${CMAKE_BINARY_DIR}/viper_libgcc/libgcc.a")
        # exports/ is beside this file in the repo and in the SDK
        set(_viper_libgcc_exports "${ELF_LOADER_DIR}/exports/libgcc.txt")
        add_custom_command(OUTPUT ${_viper_libgcc}
            COMMAND ${python} ${VIPER_SDK_TOOL_DIR}/riscv_pic_libgcc.py
                    --objdump ${_viper_objdump} --ar ${_viper_ar} --nm ${_viper_nm}
                    --exports ${_viper_libgcc_exports}
                    ${_viper_libgcc_full} ${_viper_libgcc}
            DEPENDS ${_viper_libgcc_full} ${_viper_libgcc_exports}
                    ${VIPER_SDK_TOOL_DIR}/riscv_pic_libgcc.py
            COMMENT "libgcc for a RISC-V ELF app, less what a shared object can't hold"
            VERBATIM)
    endif()
endmacro()

# Links the static libraries `libs` (with libgcc) into `elf_app`, strips it,
# and checks that the loader can load it. `output` names the custom command's
# output (it's never created, so the link runs on every build); `deps` are the
# targets that build the libraries.
macro(_viper_elf_link output elf_app libs deps)
    set(_viper_link_libs ${libs})
    # libgcc: the compiler's helpers for what the chip can't do in one
    # instruction (float division, 64-bit conversions), linked into the app
    # like any compiler's output. -nostdlib leaves it out otherwise.
    list(APPEND _viper_link_libs ${_viper_libgcc})
    get_filename_component(_viper_elf_stem ${elf_app} NAME_WE)
    set(module_check_elf "${CMAKE_BINARY_DIR}/${_viper_elf_stem}.module_check.elf")
    set(module_check_map "${CMAKE_BINARY_DIR}/${_viper_elf_stem}.module_check.map")
    # A link of the app against module_check.ld's layout (Xtensa only: the
    # RISC-V linker refuses it, discarding .got.plt, and check_app_elf.py
    # checks what the loader needs on both)
    set(_viper_module_check "")
    if(NOT CONFIG_IDF_TARGET_ARCH_RISCV)
        set(_viper_module_check COMMAND ${CMAKE_LINKER}
            -T ${MODULE_CHECK_LD}
            -Map=${module_check_map}
            -nostdlib
            --unresolved-symbols=ignore-all
            -o ${module_check_elf}
            ${elf_app})
    endif()
    add_custom_command(OUTPUT ${output}
        COMMAND ${CMAKE_C_COMPILER} ${_viper_link_arch_flags} ${cflags} ${_viper_link_libs}
                -o ${elf_app}
        COMMAND ${CMAKE_STRIP} ${strip_flags} ${elf_app}
        ${_viper_module_check}
        COMMAND ${python} ${check_app_elf} ${elf_app}
        DEPENDS ${deps} ${MODULE_CHECK_LD} ${check_app_elf}
                $<$<BOOL:${CONFIG_IDF_TARGET_ARCH_RISCV}>:${_viper_libgcc}>
        COMMENT "Build ELF: ${elf_app} and check that the loader can load it"
        )
endmacro()

# Compiles component `c`'s sources into a static library of their own, with
# the component's flags, include folders and per-file options but none of its
# link dependencies, and sets `out_target` to it. An app links only its own
# code (the firmware provides the rest at load time), yet the component's
# library target depends on every IDF library it links against, so building
# it builds ~480 IDF objects the app never uses.
function(_viper_elf_app_lib c out_target)
    idf_component_get_property(lib ${c} COMPONENT_LIB)
    idf_component_get_property(dir ${c} COMPONENT_DIR)
    get_target_property(srcs ${lib} SOURCES)
    set(t viper_elf_${c})
    add_library(${t} STATIC EXCLUDE_FROM_ALL ${srcs})
    # Usage requirements, evaluated through the component's link closure
    # without making this target depend on what it links
    target_include_directories(${t} PRIVATE $<TARGET_PROPERTY:${lib},INCLUDE_DIRECTORIES>)
    target_compile_options(${t} PRIVATE $<TARGET_PROPERTY:${lib},COMPILE_OPTIONS>)
    target_compile_definitions(${t} PRIVATE $<TARGET_PROPERTY:${lib},COMPILE_DEFINITIONS>)
    get_target_property(features ${lib} COMPILE_FEATURES)
    if(features)
        target_compile_features(${t} PRIVATE ${features})
    endif()
    # Source file properties belong to the folder that set them (the
    # component's CMakeLists.txt): copy them to this one
    foreach(src ${srcs})
        foreach(prop COMPILE_OPTIONS COMPILE_DEFINITIONS INCLUDE_DIRECTORIES COMPILE_FLAGS)
            get_source_file_property(v ${src} DIRECTORY ${dir} ${prop})
            if(v)
                set_source_files_properties(${src} PROPERTIES ${prop} "${v}")
            endif()
        endforeach()
    endforeach()
    set(${out_target} ${t} PARENT_SCOPE)
endfunction()

# One app: the project's main component (and any ELF_COMPONENTS and ELF_LIBS)
# linked into <project>.app.elf
macro(project_elf project_name)
    _viper_elf_setup()
    set(elf_app "${CMAKE_PROJECT_NAME}.app.elf")

    # Link input list of libraries to ELF
    list(PREPEND ELF_COMPONENTS "main")
    if(ELF_COMPONENTS)
        foreach(c ${ELF_COMPONENTS})
            _viper_elf_app_lib(${c} _viper_t)
            list(APPEND elf_libs "$<TARGET_FILE:${_viper_t}>")
            list(APPEND elf_dependeces ${_viper_t})
        endforeach()
    endif()
    if (ELF_LIBS)
        list(APPEND elf_libs "${ELF_LIBS}")
    endif()
    spaces2list(elf_libs)

    _viper_elf_link(elf_app ${elf_app} "${elf_libs}" "${elf_dependeces}")
    add_custom_target(elf ALL DEPENDS elf_app)
endmacro()

# Several apps from one project: each name is a component of the project (a
# folder in EXTRA_COMPONENT_DIRS), linked on its own into <name>.app.elf. For
# families of small apps, such as apps/screensavers, that would otherwise each
# need a project of their own. Each component defines its own app_main()
# (VIPER_APP()), so they can't share a library; shared code goes in headers.
macro(project_elfs)
    _viper_elf_setup()
    set(_viper_elf_outputs "")
    foreach(_viper_elf_name ${ARGN})
        _viper_elf_app_lib(${_viper_elf_name} _viper_t)
        _viper_elf_link(elf_${_viper_elf_name}_app ${_viper_elf_name}.app.elf
            "$<TARGET_FILE:${_viper_t}>" ${_viper_t})
        list(APPEND _viper_elf_outputs elf_${_viper_elf_name}_app)
    endforeach()
    add_custom_target(elf ALL DEPENDS ${_viper_elf_outputs})
endmacro()
