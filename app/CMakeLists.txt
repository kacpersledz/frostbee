# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(frostbee)

target_sources(app PRIVATE src/main.c src/watchdog.c)
target_include_directories(app PRIVATE src)

# Match the add-on's light_switch sample. The prebuilt archive uses a plain
# ELF object for weak buffers. Keep just their storage overrides in ELF too.
target_sources(app PRIVATE src/zboss_mem_globals.c)
if(CONFIG_LTO)
  set_source_files_properties(src/zboss_mem_globals.c PROPERTIES COMPILE_OPTIONS -fno-lto)
endif()
