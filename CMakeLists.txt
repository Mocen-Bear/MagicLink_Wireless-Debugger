# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(magiclink)

# ESP-IDF 6.1's esp32s3.rom.ld omits the ROM slot Basic11BGSched_ptr that
# libpp.a(wdev.o) initializes in wdev_data_init. The shim is defined in
# main/rom_sched_ptr.c; force-pull it so the archive member is always linked.
target_link_options(${CMAKE_PROJECT_NAME}.elf PRIVATE "-Wl,-u,Basic11BGSched_ptr")
