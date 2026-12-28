// SPDX-License-Identifier: MIT
#pragma once
#include <string.h>
#include "weather_display.h"
#include "panel.h"
#include "dashboard_assets.h"

struct screen {
	char temperature[7], humidity[4], pressure[6];
	uint8_t charge_width;
	bool stale, inverted;
};

/* The range checks below limit the integer parts to 2, 3 and 4 digits. */
static char *integer_text(char *dst, uint16_t value)
{
	unsigned divisor = 1;
	while (value / divisor >= 10)
		divisor *= 10;
	do {
		*dst++ = '0' + value / divisor;
		value %= divisor;
		divisor /= 10;
	} while (divisor);
	*dst = 0;
	return dst;
}

static void format_screen(struct screen *s, struct weather w)
{
	*s = (struct screen){.inverted = w.inverted, .charge_width = BATTERY_UNAVAILABLE};
	if (w.battery <= 200) {
		s->charge_width = (w.battery * 24 + 100) / 200;
		if (w.battery && !s->charge_width) {
			s->charge_width = 1;
		}
	}
	/* Reject the entire snapshot if any BME280 channel is out of range. */
	if ((w.environment != ENV_VALID && w.environment != ENV_STALE) ||
	    w.temperature < -4000 || w.temperature > 8500 || w.humidity > 10000 ||
	    w.pressure < 300 || w.pressure > 1100) {
		strcpy(s->temperature, "--");
		strcpy(s->humidity, "--");
		strcpy(s->pressure, "--");
		return;
	}
	s->stale = w.environment == ENV_STALE;
	int t = w.temperature;
	unsigned tenths = ((t < 0 ? -t : t) + 5) / 10;
	char *p = s->temperature;
	if (t < 0 && tenths)
		*p++ = '-';
	p = integer_text(p, tenths / 10);
	*p++ = '.';
	*p++ = '0' + tenths % 10;
	*p = '\0';
	integer_text(s->humidity, (w.humidity + 50) / 100);
	integer_text(s->pressure, w.pressure);
}

struct strip {
	int left, right;
	uint8_t *data;
};

static void pixel(struct strip *f, int x, int y)
{
	if (x < f->left || x >= f->right || (unsigned)y >= PANEL_HEIGHT)
		return;
	unsigned bit = PANEL_HEIGHT - 1 - y;
	f->data[(x - f->left) * COLUMN_BYTES + bit / 8] &= ~(0x80 >> (bit % 8));
}

static void bar(struct strip *f, int x, int y, int w, int h)
{
	int end = x + w;
	if (x < f->left)
		x = f->left;
	for (; x < end && x < f->right; x++)
		for (int j = y; j < y + h; j++)
			pixel(f, x, j);
}

static void sprite(struct strip *f, int x, int y, sprite_t s)
{
	int start = x < f->left ? f->left - x : 0;
	for (int col = start; col < s.w && x + col < f->right; col++) {
		for (int row = 0; row < s.h; row++) {
			int i = row * s.w + col;
			if (s.bits[i / 8] & (0x80 >> (i % 8)))
				pixel(f, x + col, y + row);
		}
	}
}

/* Landscape coordinates for the 416 x 240 panel. */
static void layout(struct strip *f)
{
	bar(f, 4, 24, 408, 2);
	bar(f, 4, 82, 408, 2);
	bar(f, 199, 88, 2, 148);
	bar(f, 4, 163, 191, 2);
	bar(f, 205, 135, 207, 1);
	bar(f, 205, 170, 207, 1);
	sprite(f, 10, 84, inside_title);
	sprite(f, 210, 84, outside_title);
	sprite(f, 6, 115, inside_temp);
	sprite(f, 4, 185, inside_rh);
	sprite(f, 207, 107, outside_temp);
	sprite(f, 206, 142, outside_rh);
	sprite(f, 205, 172, gauge);
}

/* Each row is 12 pixels wide, bit 11 on the left. */
static void weather_icon(struct strip *f, int x, int y, unsigned code)
{
	static const uint16_t icons[][12] = {
	    {0x000, 0x1f8, 0x30c, 0x30c, 0x018, 0x030, 0x060, 0x060, 0x000, 0x060,
	     0x060}, // unknown
	    {0x060, 0x462, 0x204, 0x0f0, 0x108, 0xd0b, 0xd0b, 0x108, 0x0f0, 0x204, 0x462,
	     0x060},								    // sun
	    {0x078, 0x0e0, 0x1c0, 0x3c0, 0x3c0, 0x3e0, 0x3f1, 0x1ff, 0x0fe, 0x07c}, // moon
	    {0x100, 0x540, 0x380, 0xaba, 0x344, 0x082, 0x306, 0x401, 0x401, 0x3fe}, // partly cloudy
	    {0, 0, 0x0f0, 0x108, 0x204, 0x606, 0x801, 0x801, 0x801, 0x7fe},	    // cloudy
	    {0x0f0, 0x108, 0x204, 0x606, 0x801, 0x801, 0x7fe, 0, 0x222, 0x444},	    // rain
	    {0x0f0, 0x108, 0x204, 0x606, 0x801, 0x801, 0x7fe, 0, 0x249, 0x492, 0x249,
	     0x492}, // pouring
	    {0x060, 0x264, 0x168, 0x4f2, 0x264, 0xfff, 0x264, 0x4f2, 0x168, 0x264, 0x060}, // snow
	    {0x0f0, 0x108, 0x204, 0x606, 0x801, 0x801, 0x7fe, 0, 0x224, 0x44e, 0x004},	   // sleet
	    {0, 0x1f8, 0, 0x7fe, 0, 0xff0, 0, 0x3ff, 0, 0x7fc},				   // fog
	    {0x0f0, 0x108, 0x204, 0x606, 0x801, 0x801, 0x7fe, 0, 0x666, 0x666, 0, 0x180},  // hail
	    {0x038, 0x070, 0x0e0, 0x1c0, 0x380, 0x3fc, 0x078, 0x0f0, 0x0e0, 0x0c0, 0x180,
	     0x100}, // lightning
	    {0x0f0, 0x108, 0x204, 0x606, 0x801, 0x801, 0x7fe, 0x060, 0x2c2, 0x4f4, 0x060, 0x0c0},
	    {0x038, 0x044, 0x004, 0xff8, 0x006, 0x001, 0x7fe, 0, 0xff0, 0x008, 0x048,
	     0x030}, // wind
	    {0x0f0, 0x108, 0x204, 0x606, 0x801, 0x801, 0x7fe, 0, 0xff0, 0x008, 0x748, 0x030},
	    {0x060, 0x090, 0x090, 0x168, 0x168, 0x264, 0x264, 0x402, 0x462, 0x801,
	     0xfff}, // exceptional
	};
	if (code >= sizeof(icons) / sizeof(icons[0]))
		code = 0;
	for (int row = 0; row < 12; ++row)
		for (int col = 0; col < 12; ++col)
			if (icons[code][row] & (0x800 >> col))
				bar(f, x + col * 2, y + row * 2, 2, 2);
}
// Narrow, bold numerals. Scale each group to fit signs and extra digits.
static void number(struct strip *f, int x, int y, int width, int height, const char *s,
		   sprite_t suffix)
{
	static const uint8_t digits[][11] = {
	    {62, 99, 99, 99, 99, 99, 99, 99, 99, 99, 62},
	    {12, 28, 60, 12, 12, 12, 12, 12, 12, 12, 63},
	    {62, 99, 99, 3, 6, 12, 24, 48, 96, 96, 127},
	    {62, 99, 3, 3, 6, 30, 3, 3, 3, 99, 62},
	    {6, 14, 30, 30, 54, 54, 102, 127, 6, 6, 6},
	    {127, 96, 96, 96, 126, 3, 3, 3, 3, 99, 62},
	    {62, 99, 96, 96, 126, 99, 99, 99, 99, 99, 62},
	    {127, 3, 6, 6, 12, 12, 24, 24, 48, 48, 48},
	    {62, 99, 99, 99, 99, 62, 99, 99, 99, 99, 62},
	    {62, 99, 99, 99, 99, 99, 63, 3, 3, 99, 62},
	};
	if (x >= f->right || x + width <= f->left)
		return;
	int units = 0;
	for (const char *p = s; *p; ++p)
		units += *p == '.' ? 3 : 8;
	int space = width - suffix.w - 2;
	int used = units * height / 12;
	if (used > space)
		used = space;
	x += (space - used) / 2;
	int pos = 0;
	for (; *s; ++s) {
		int start = x + pos * used / units;
		pos += *s == '.' ? 3 : 8;
		int w = x + pos * used / units - start - 1;
		if (*s == '.' || *s == '-') {
			bar(f, start, y + (*s == '.' ? height - 3 : height / 2), w, 3);
			continue;
		}
		if (*s < '0' || *s > '9') {
			continue;
		}
		for (int j = 0; j < height; ++j) {
			unsigned bits = digits[*s - '0'][j * 11 / height];
			for (int i = 0; i < w; ++i) {
				if (bits & (64 >> (i * 7 / w)))
					pixel(f, start + i, y + j);
			}
		}
	}
	sprite(f, x + used + 2, y + (height - suffix.h) / 2, suffix);
}

static void forecast_strip(struct strip *f)
{
	for (int i = 0; i < 5; i++) {
		int x = 3 + 82 * i;
		if (x >= f->right || x + 82 <= f->left)
			continue;
		if (i)
			bar(f, x, 34, 2, 40);
		sprite(f, x + (82 - hour_missing.w) / 2, 31, hour_missing);
		weather_icon(f, x + 5, 47, 0);
		sprite(f, x + 34, 48, temp_missing);
		sprite(f, x + 34, 65, dashes);
		for (int m = 0; m < 2; m++) {
			int left = x + 34 + dashes.w + 3 + 6 * m;
			bar(f, left, 67, 5, 1);
			for (int j = 0; j < 5; j += 2)
				bar(f, left + j, 68, 1, 4);
		}
	}
}

static void empty_charts(struct strip *f)
{
	/* Indoor temperature and RH, outdoor temperature and RH, pressure. */
	static const struct plot {
		int16_t x, y, w, h;
	} plots[] = {{126, 92, 69, 65},
		     {126, 170, 69, 62},
		     {325, 90, 87, 41},
		     {325, 139, 87, 28},
		     {232, 196, 169, 30}};
	for (unsigned i = 0; i < sizeof(plots) / sizeof(plots[0]); i++) {
		struct plot p = plots[i];
		bar(f, p.x - 2, p.y, 1, p.h);
		sprite(f, p.x + (p.w - dashes.w) / 2, p.y + (p.h - dashes.h) / 2, dashes);
	}
	const struct plot p = plots[4];
	const sprite_t *labels[] = {&ago24, &ago18, &ago12, &ago6, &now_label};
	int baseline = p.y + p.h + 1;
	bar(f, p.x - 2, baseline, p.w + 2, 2);
	for (int i = 0; i <= 4; i++) {
		int x = p.x + i * (p.w - 1) / 4;
		sprite(f, x - labels[i]->w / 2, baseline + 3, *labels[i]);
		if (i) {
			for (int y = p.y + 2; y < baseline; y += 4) {
				/* Leave the center of the missing-data marker clear. */
				if (i != 2 || y != p.y + (p.h - dashes.h) / 2 + 3) {
					bar(f, x, y, 1, 1);
				}
			}
		}
	}
}

static void render_strip(const void *context, unsigned x, unsigned count, uint8_t *out)
{
	const struct screen *s = context;
	struct strip strip = {x, x + count, out};
	struct strip *f = &strip;
	memset(out, 0xff, count * COLUMN_BYTES);
	layout(f);
	if (s->stale) {
		sprite(f, 94, 86, hourglass);
		sprite(f, 321, 177, hourglass);
	}
	sprite(f, 8, 4, date_missing);
	sprite(f, 376, 4, battery_icon);
	if (s->charge_width == BATTERY_UNAVAILABLE)
		sprite(f, 393, 8, unknown_charge);
	else
		bar(f, 408 - s->charge_width, 8, s->charge_width, 7);
	forecast_strip(f);
	number(f, 31, 116, 69, 32, s->temperature, celsius);
	number(f, 31, 186, 69, 32, s->humidity, percent);
	number(f, 228, 105, 69, 26, "--", small_celsius);
	number(f, 228, 140, 69, 26, "--", small_percent);
	number(f, 233, 174, 84, 18, s->pressure, hpa);
	sprite(f, 412 - trend_missing.w, 179, trend_missing);
	empty_charts(f);
	if (s->inverted) {
		for (unsigned i = 0; i < count * COLUMN_BYTES; i++)
			out[i] = ~out[i];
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
