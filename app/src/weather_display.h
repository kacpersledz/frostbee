// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#include <stdbool.h>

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
};

void display_submit(struct weather values);
void display_run(void);

#define BATTERY_UNAVAILABLE UINT8_MAX

/* Producer-owned snapshot. Merge independent samples before replacing
 * the queued copy so a skipped frame cannot lose a battery update. */
static inline void weather_battery(struct weather *w, uint8_t charge)
{
	if (charge <= 200) {
		w->battery = charge;
	}
}
