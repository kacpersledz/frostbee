// SPDX-License-Identifier: MIT
// Adapted from qxtno/espressbee-display (d70b014).
#pragma once

#include <string.h>
#include <stdbool.h>
#include <stdint.h>

enum { OUTSIDE_TEMPERATURE = 1, OUTSIDE_HUMIDITY = 2 };
typedef struct {
    int16_t temperature_outside;
    uint16_t humidity_outside;
    uint8_t available;
} outside_t;

typedef struct {
    int16_t temperature, pressure_tenths;
    uint16_t humidity;
} measurement_t;

enum { IN_TEMP, IN_RH, OUT_TEMP, OUT_RH, PRESSURE, METRICS };
enum { SLOTS = 48, SLOT_SECONDS = 1800, HISTORY_VERSION = 0x48490101 };

typedef struct {
    int64_t last_slot;
    uint32_t version;
    uint8_t newest;
    uint8_t valid[SLOTS];
    // Hundredths of °C and %RH, tenths of hPa. Invalid cells are never read.
    int16_t values[METRICS][SLOTS];
    int16_t pressure_change; // INT16_MIN until both endpoints are known
} measurements_t;

static inline bool history_compatible(const measurements_t *h, int64_t now)
{
    if (h->version != HISTORY_VERSION || h->newest >= SLOTS ||
        h->last_slot < 0 || h->last_slot > now) return false;
    for (unsigned i = 0; i < SLOTS; ++i) {
        if (h->valid[i] >= (1U << METRICS)) return false;
    }
    return true;
}

static inline void history_outside(measurements_t *h, outside_t out)
{
    unsigned i = h->newest;
    if (out.available & OUTSIDE_TEMPERATURE) {
        h->values[OUT_TEMP][i] = out.temperature_outside;
        h->valid[i] |= 1 << OUT_TEMP;
    }
    if (out.available & OUTSIDE_HUMIDITY) {
        h->values[OUT_RH][i] = out.humidity_outside;
        h->valid[i] |= 1 << OUT_RH;
    }
}

static inline void history_record(measurements_t *h, int64_t now, const measurement_t *local,
                                  outside_t out)
{
    now -= now % SLOT_SECONDS;
    if (!history_compatible(h, now)) {
        memset(h, 0, sizeof(*h));
        h->pressure_change = INT16_MIN;
        h->version = HISTORY_VERSION;
        h->last_slot = now;
    } else {
        int64_t steps = (now - h->last_slot) / SLOT_SECONDS;
        if (!steps) return;
        h->last_slot += steps * SLOT_SECONDS;
        // Bound work even after a long outage. Only the final eviction is
        // exactly 24 hours before the incoming pressure sample.
        if (steps > SLOTS) {
            memset(h->valid, 0, sizeof(h->valid));
            steps = 1;
        }
        h->pressure_change = INT16_MIN;
        while (steps--) {
            h->newest = (h->newest + 1) % SLOTS;
            if (!steps && local && (h->valid[h->newest] & (1 << PRESSURE))) {
                h->pressure_change = local->pressure_tenths - h->values[PRESSURE][h->newest];
            }
            h->valid[h->newest] = 0;
        }
    }
    unsigned i = h->newest;
    if (local) {
        h->values[IN_TEMP][i] = local->temperature;
        h->values[IN_RH][i] = local->humidity;
        h->values[PRESSURE][i] = local->pressure_tenths;
        h->valid[i] |= (1 << IN_TEMP) | (1 << IN_RH) | (1 << PRESSURE);
    }
    history_outside(h, out);
}
