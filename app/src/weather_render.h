// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <string.h>
#include "weather_display.h"
#include "panel.h"

struct screen {
	char lines[4][12];
};

/* Five columns per glyph, top pixel in bit zero. */
static const uint8_t digits[][5] = {
	{62,65,65,65,62}, {0,66,127,64,0}, {98,81,73,73,70},
	{34,65,73,73,54}, {24,20,18,127,16}, {39,69,69,69,57},
	{62,73,73,73,48}, {1,113,9,5,3}, {54,73,73,73,54},
	{6,73,73,73,62},
};

static const uint8_t symbols[][5] = {
	{0}, {8,8,8,8,8}, {0,96,96,0,0}, {3,3,0,0,0},
	{62,65,65,65,34}, {127,8,8,8,127}, {127,9,25,41,70},
	{99,19,8,100,99}, {127,8,4,4,120}, {127,9,9,9,6},
	{32,84,84,84,120}, {127,73,73,73,54}, {126,9,9,9,126},
	{1,1,127,1,1},
};

static const uint8_t *glyph(char ch)
{
	if (ch >= '0' && ch <= '9') {
		return digits[ch - '0'];
	}
	const char *keys = " -.*CHR%hPaBAT";
	const char *p = strchr(keys, ch);

	return p && *p ? symbols[p - keys] : symbols[0];
}

/* Right align the integer part in the first four cells. */
static void number(char *line, unsigned value)
{
	int i = 4;

	do {
		line[--i] = '0' + value % 10;
		value /= 10;
	} while (value && i);
}

static void format_screen(struct screen *s, struct weather w)
{
	*s = (struct screen){{"    .0 *C", "    .0 % RH", "     hPa", "     % BAT"}};
	for (int i = 0; i < 2; ++i) {
		int raw = i ? w.humidity : w.temperature;
		unsigned tenths = ((raw < 0 ? -raw : raw) + 5) / 10;

		number(s->lines[i], tenths / 10);
		if (raw < 0 && tenths) {
			s->lines[i][tenths >= 100 ? 1 : 2] = '-';
		}
		s->lines[i][5] += tenths % 10;
	}
	number(s->lines[2], w.pressure);
	if (w.battery <= 200) {
		number(s->lines[3], (w.battery + 1) / 2);
	} else {
		memcpy(s->lines[3] + 2, "--", 2);
	}
}

static void render_strip(const void *context, unsigned x, unsigned count, uint8_t *out)
{
	const struct screen *s = context;

	memset(out, 0xff, count * COLUMN_BYTES);
	for (unsigned i = 0; i < count; ++i, ++x, out += COLUMN_BYTES) {
		if (x < 10 || x >= 406) {
			continue;
		}
		unsigned cell = (x - 10) / 36;
		unsigned col = (x - 10) / 6 % 6;

		if (col == 5) {
			continue;
		}
		for (unsigned row = 0; row < 4; ++row) {
			uint8_t bits = glyph(s->lines[row][cell])[col];

			for (unsigned y = 0; y < 42; ++y) {
				if (bits & (1U << (y / 6))) {
					unsigned bit = PANEL_HEIGHT - 1 - (row * 60 + 9 + y);

					out[bit / 8] &= ~(0x80 >> (bit % 8));
				}
			}
		}
	}
}

/* Only the consumer owns the last confirmed rendering. The fixed-size
 * strings are fully initialized, including bytes after the terminators. */
struct display_state {
	struct screen visible;
	bool valid;
};

static int display_update(struct display_state *state, struct weather values)
{
	struct screen next;

	format_screen(&next, values);
	if (state->valid && !memcmp(&next, &state->visible, sizeof(next))) {
		return 0;
	}
	int rc = panel_refresh(render_strip, &next);

	/* Even a shutdown failure can leave a different image on the glass. */
	state->valid = rc == 0;
	if (state->valid) {
		state->visible = next;
	}
	return rc;
}
