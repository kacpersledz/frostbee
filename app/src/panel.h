// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

/* Synchronous. The source must be repeatable for multi-plane displays.
 * One column per x, bottom pixel first, MSB first, white = 1. */
typedef void (*panel_source)(const void *context, unsigned x, unsigned count,
			     uint8_t *columns);
#define PANEL_WIDTH 416
#define PANEL_HEIGHT 240
#define COLUMN_BYTES (PANEL_HEIGHT / 8)

int panel_refresh(panel_source render, const void *context, const void *previous,
		  panel_source header, unsigned scan_width);
