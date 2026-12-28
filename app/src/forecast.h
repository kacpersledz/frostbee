// SPDX-License-Identifier: MIT
// Adapted from qxtno/espressbee-display (d70b014).
#pragma once

#include <stdint.h>

#define FORECAST_COUNT 5
#define FORECAST_MAX_TTL 7200

// Keep the RTC row free of padding for the display change comparison.
typedef struct __attribute__((packed)) {
    uint16_t minute; // Local minute plus one. Zero initializes to an absent slot.
    uint16_t rain;   // Tenths of mm, UINT16_MAX if missing.
    int16_t temperature; // Tenths of °C, INT16_MIN if missing.
    uint8_t condition;
} forecast_point_t;

typedef struct {
    forecast_point_t points[FORECAST_COUNT];
} forecast_t;
