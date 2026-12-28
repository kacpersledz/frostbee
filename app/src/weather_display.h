// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

struct weather {
	int16_t temperature; /* hundredths °C */
	uint16_t humidity;   /* hundredths % */
	int16_t pressure;    /* hPa */
	uint8_t battery;     /* half % */
};

void display_submit(struct weather values);
void display_run(void);
