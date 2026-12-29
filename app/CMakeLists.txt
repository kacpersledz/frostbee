# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(frostbee)

# CMake honors SOURCE_DATE_EPOCH for reproducible builds.
string(TIMESTAMP build_date "%Y%m%d" UTC)
target_compile_definitions(app PRIVATE FROSTBEE_BUILD_DATE="${build_date}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/build_date.txt" "${build_date}\n")

zephyr_get(SSD1683_DIAGNOSTIC)
if(SSD1683_DIAGNOSTIC)
  if(NOT CONFIG_DT_HAS_SOLOMON_SSD1683_BWR_ENABLED OR NOT CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT OR CONFIG_ZIGBEE_ADD_ON)
    message(FATAL_ERROR "Use the dedicated WD_2 diagnostic DEV configuration")
  endif()
  zephyr_get(SSD1683_READ)
  if(SSD1683_READ)
    if(CONFIG_SPI)
      message(FATAL_ERROR "Shared SDA requires SPI disabled")
    endif()
    target_sources(app PRIVATE src/ssd1683_read.c)
    return()
  endif()
  zephyr_get(SSD1683_FAST_FULL)
  if(SSD1683_FAST_FULL)
    target_compile_definitions(app PRIVATE SSD1683_FAST_FULL)
  endif()
  target_sources(app PRIVATE src/ssd1683_diag.c)
  target_compile_definitions(app PRIVATE FROSTBEE_SSD1683)
  return()
endif()

target_sources(app PRIVATE src/main.c)
target_include_directories(app PRIVATE src)

# Match the add-on's light_switch sample. The prebuilt archive uses a plain
# ELF object for weak buffers. Keep just their storage overrides in ELF too.
target_sources(app PRIVATE src/zboss_mem_globals.c)
if(CONFIG_LTO)
  set_source_files_properties(src/zboss_mem_globals.c PROPERTIES COMPILE_OPTIONS -fno-lto)
endif()

if(CONFIG_DT_HAS_WEACT_UC8253C_370BW_ENABLED OR CONFIG_DT_HAS_SOLOMON_SSD1683_BWR_ENABLED)
  target_sources(app PRIVATE src/weather_display.c src/date.c src/dashboard.c)
  target_compile_definitions(app PRIVATE FROSTBEE_DISPLAY)
  if(CONFIG_DT_HAS_SOLOMON_SSD1683_BWR_ENABLED)
    target_sources(app PRIVATE src/ssd1683.c)
    target_compile_definitions(app PRIVATE FROSTBEE_SSD1683)
  else()
    target_sources(app PRIVATE src/uc8253c.c)
  endif()
endif()
