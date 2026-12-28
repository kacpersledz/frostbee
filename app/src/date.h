// SPDX-License-Identifier: MIT
// Adapted from qxtno/espressbee-display (d70b014).
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>

typedef struct {
    uint8_t weekday, day, month; // Sunday = 0, January = 1, day = 0 when unavailable
} calendar_date_t;

typedef struct {
    bool valid;
    int64_t offset; // Zigbee UTC seconds minus uptime seconds
    int32_t zone, shift;
    uint32_t start, end;
} date_reference_t;

bool date_initialize(date_reference_t *ref, const uint8_t *records, size_t length, time_t now);
time_t local_seconds(const date_reference_t *ref, time_t now);
calendar_date_t date_at(const date_reference_t *ref, time_t now);
void date_format(char *line, size_t capacity, calendar_date_t date);
