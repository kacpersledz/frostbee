// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#include <stdbool.h>

struct weather {
	int16_t temperature; /* hundredths °C */
	uint16_t humidity;   /* hundredths % */
	int16_t pressure;    /* hPa */
	uint8_t battery;     /* half % */
	bool environment_valid; /* BME280 channels sampled together */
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
