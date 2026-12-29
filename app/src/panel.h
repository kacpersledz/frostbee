// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

/* Synchronous. The source must be repeatable for multi-plane displays.
 * One column per x, bottom pixel first, MSB first, white = 1. */
typedef void (*panel_source)(const void *context, unsigned x, unsigned count,
			     uint8_t *columns);
#ifdef FROSTBEE_SSD1683
#define PANEL_WIDTH 400
#define PANEL_HEIGHT 300
#define PANEL_PARTIAL 0
#else
#define PANEL_WIDTH 416
#define PANEL_HEIGHT 240
#define PANEL_PARTIAL 1
#endif
#define COLUMN_BYTES ((PANEL_HEIGHT + 7) / 8)

int panel_refresh(panel_source render, const void *context, const void *previous,
		  panel_source header, unsigned scan_width);
