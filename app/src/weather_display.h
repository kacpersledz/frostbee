// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "dashboard.h"

enum environment_state {
	ENV_UNAVAILABLE,
	ENV_VALID,
	ENV_STALE,
};

struct weather {
	int16_t temperature; /* hundredths °C */
	uint16_t humidity;   /* hundredths % */
	int16_t pressure;    /* hPa */
	uint8_t battery;     /* half % */
	uint8_t environment; /* enum environment_state, shared by all three channels */
	bool inverted;
	uint8_t outside_stale;
	bool force, ota, clock_enabled, header_only;
	uint16_t minute;
#ifndef FROSTBEE_SSD1683
	uint16_t limit;
#endif
	int16_t pressure_tenths;
	calendar_date_t date;
	outside_t outside;
	forecast_t forecast;
	charts_t charts;
};

void display_submit(struct weather values);
void display_run(void);
void dashboard_startup(struct weather *local);
void dashboard_sample_due(unsigned delay_ms);
void dashboard_cycle(struct weather *local, bool manual);
void dashboard_local(struct weather *local);
void dashboard_cancel(void);
void dashboard_ota(bool enabled);
void dashboard_register(void);

#define BATTERY_UNAVAILABLE UINT8_MAX

/* Producer-owned snapshot. Merge independent samples before replacing
 * the queued copy so a skipped frame cannot lose a battery update. */
static inline void weather_battery(struct weather *w, uint8_t charge)
{
	if (charge <= 200) {
		w->battery = charge;
	}
}
