cmake_minimum_required(VERSION 3.20)

# Build only main; the app gets everything else from the firmware at load time
set(COMPONENTS "main" CACHE STRING "List of components to include")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(duke3d C CXX)

include(../sdk/viper_sdk.cmake)

# The shared game libraries this app uses (components/gfx: the message
# screen); the simulator reads this line too
set(VIPER_LIBS gfx)

# Link without sorting the dynamic relocations (-z nocombreloc). With the
# engine's 400-odd calls into the firmware the PLT takes two chunks, and the
# Xtensa linker's own RTLD relocations for them (two a chunk, which Viper's
# loader ignores) can be sorted apart by the R_XTENSA_NONE entries they tie
# with, which makes it assert as the app's layout shifts (BFD's
# elf32-xtensa.c, elf_xtensa_finish_dynamic_sections). Unsorted, they stay
# together. ELF_LIBS is appended to the link's command line, so it carries the
# flag; the SDK has no other way in yet.
set(ELF_LIBS -Wl,-z,nocombreloc)

project_elf(duke3d)
