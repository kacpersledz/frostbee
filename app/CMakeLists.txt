# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(frostbee)

# CMake honors SOURCE_DATE_EPOCH for reproducible builds.
string(TIMESTAMP build_date "%Y%m%d" UTC)
target_compile_definitions(app PRIVATE FROSTBEE_BUILD_DATE="${build_date}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/build_date.txt" "${build_date}\n")

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE src)

# Match the add-on's light_switch sample. The prebuilt archive uses a plain
# ELF object for weak buffers. Keep just their storage overrides in ELF too.
target_sources(app PRIVATE src/zboss_mem_globals.c)
if(CONFIG_LTO)
  set_source_files_properties(src/zboss_mem_globals.c PROPERTIES COMPILE_OPTIONS -fno-lto)
endif()

if(CONFIG_DT_HAS_WEACT_UC8253C_370BW_ENABLED)
  target_sources(app PRIVATE src/uc8253c.c src/weather_display.c src/date.c src/dashboard.c)
  target_compile_definitions(app PRIVATE FROSTBEE_DISPLAY)
endif()
