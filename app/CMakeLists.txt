# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(frostbee)

target_sources(app PRIVATE src/main.c src/watchdog.c)
target_include_directories(app PRIVATE src)
