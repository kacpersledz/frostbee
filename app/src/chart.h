// SPDX-License-Identifier: MIT
// Adapted from qxtno/espressbee-display (d70b014).
#pragma once

#include "history.h"

typedef struct {
    int16_t low, high; // tenths of the displayed unit
    uint8_t y[SLOTS]; // offset from top, UINT8_MAX for missing
} chart_t;

typedef struct {
    chart_t metric[METRICS];
    int16_t pressure_change; // INT16_MIN until both endpoints are known
} charts_t;

typedef struct {
    int x, y, width, height, min_span;
} plot_t;

static const plot_t plots[METRICS] = {
#ifdef FROSTBEE_SSD1683
    [IN_TEMP] = {126, 92, 69, 61, 20},
    [IN_RH] = {126, 165, 69, 57, 100},
    [OUT_TEMP] = {326, 92, 69, 61, 20},
    [OUT_RH] = {326, 165, 69, 57, 100},
    [PRESSURE] = {26, 254, 358, 30, 40},
#else
    [IN_TEMP] = {126, 92, 69, 65, 20},
    [IN_RH] = {126, 170, 69, 62, 100},
    [OUT_TEMP] = {325, 90, 87, 41, 20},
    [OUT_RH] = {325, 139, 87, 28, 100},
    [PRESSURE] = {232, 196, 169, 30, 40},
#endif
};

static inline void chart_scale(chart_t *c, const measurements_t *h, int metric)
{
    const plot_t p = plots[metric];
    int min = INT16_MAX, max = INT16_MIN;
    memset(c->y, UINT8_MAX, sizeof(c->y));
    for (int i = 0; i < SLOTS; ++i) {
        if (!(h->valid[i] & (1 << metric))) continue;
        int v = h->values[metric][i];
        if (v < min) min = v;
        if (v > max) max = v;
    }
    if (max < min) {
        c->low = c->high = 0;
        return;
    }
    // Round outwards to tenths for temperature and integers for RH and pressure.
    int tick = metric == IN_TEMP || metric == OUT_TEMP ? 1 : 10;
    int step = tick * (metric == PRESSURE ? 1 : 10);
    int low = (min - (min < 0 ? step - 1 : 0)) / step;
    int high = (max + (max > 0 ? step - 1 : 0)) / step;
    int span = p.min_span / tick;
    if (high - low < span) {
        low -= (span - (high - low)) / 2;
        if (metric == IN_RH || metric == OUT_RH) {
            if (low < 0) low = 0;
            if (low > 100 - span) low = 100 - span;
        }
        high = low + span;
    }
    c->low = low * tick;
    c->high = high * tick;
    int range = (high - low) * step;
    for (int col = 0; col < SLOTS; ++col) {
        int i = (h->newest + 1 + col) % SLOTS;
        if (h->valid[i] & (1 << metric)) {
            int offset = high * step - h->values[metric][i];
            c->y[col] = (offset * (p.height - 2) + range / 2) / range;
        }
    }
}

static inline void chart_prepare(charts_t *charts, const measurements_t *h)
{
    for (int m = 0; m < METRICS; ++m) chart_scale(&charts->metric[m], h, m);
    charts->pressure_change = h->pressure_change;
}
