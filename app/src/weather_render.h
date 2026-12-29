// SPDX-License-Identifier: MIT
#pragma once
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include "dashboard_font.h"
#include "weather_display.h"
#include "panel.h"
#include "dashboard_assets.h"

struct screen {
	uint8_t outside_stale;
	char temperature[7], humidity[4], pressure[6];
	uint8_t charge_width;
	bool stale, inverted, ota;
	char clock[6];
	char outside_temp[8], outside_rh[4], date[48];
	forecast_t forecast;
	charts_t charts;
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

static void format_header(struct screen *s, struct weather w)
{
	memset(s->clock, 0, sizeof(s->clock));
	memset(s->date, 0, sizeof(s->date));
	if (w.clock_enabled) {
		if (w.date.day && w.minute < 1440)
			snprintf(s->clock, sizeof(s->clock), "%02u:%02u", w.minute / 60 % 24, w.minute % 60);
		else
			strcpy(s->clock, "--:--");
	}
	date_format(s->date, sizeof(s->date), w.date);
}

static void format_screen(struct screen *s, struct weather w)
{
	*s = (struct screen){.inverted = w.inverted, .charge_width = BATTERY_UNAVAILABLE};
	s->forecast = w.forecast;
	s->ota = w.ota;
	format_header(s, w);
	s->charts = w.charts;
	s->outside_stale = w.outside_stale;
	strcpy(s->outside_temp, "--");
	strcpy(s->outside_rh, "--");
	if (w.outside.available & OUTSIDE_TEMPERATURE) {
		int t = w.outside.temperature_outside;
		int tenths = (abs(t) + 5) / 10;
		snprintf(s->outside_temp, sizeof(s->outside_temp), "%s%d.%d",
			 t < 0 && tenths ? "-" : "", tenths / 10, tenths % 10);
	}
	if (w.outside.available & OUTSIDE_HUMIDITY)
		integer_text(s->outside_rh, (w.outside.humidity_outside + 50) / 100);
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

static uint8_t next_glyph(const char **text)
{
    static const char *const symbols[] = {"°", "ą", "ł", "ś", "ź"};
    uint8_t ch = *(*text)++;
    if (ch >= 32 && ch <= 126) return ch;
    for (unsigned i = 0; i < sizeof(symbols) / sizeof(*symbols); ++i) {
        if (ch == (uint8_t)symbols[i][0] && **text == symbols[i][1]) {
            ++*text;
            return 127 + i;
        }
    }
    return '?';
}

static unsigned text(struct strip *frame, unsigned x, unsigned y,
                          const char *text, uint8_t scale)
{
    if (!scale || scale > 16 || y >= PANEL_HEIGHT) return 0;
    unsigned start = x;
    while (*text) {
        const uint8_t *glyph = glyphs[next_glyph(&text) - 32];
        unsigned width = 0;
        for (unsigned row = 0; row < 8; ++row) {
            for (unsigned col = 0; col < 8; ++col) {
                if (glyph[row] & (1 << col)) {
                    if (col + 1 > width) width = col + 1;
                    if (frame && x < PANEL_WIDTH) {
                        bar(frame,
                            x + col * scale, y + row * scale, scale, scale);
                    }
                }
            }
        }
        x += width ? width * scale + 1 : 4 * scale;
    }
    return x - start;
}

static void format_rain(char *s, size_t n, uint16_t rain)
{
    if (rain == UINT16_MAX) snprintf(s, n, "--");
    else if (rain % 10) snprintf(s, n, "%u.%u", rain / 10, rain % 10);
    else snprintf(s, n, "%u", rain / 10);
}

static void decimal(char *s, size_t n, int tenths)
{
    unsigned magnitude = tenths < 0 ? 0u - (unsigned)tenths : (unsigned)tenths;
    snprintf(s, n, "%s%u.%u", tenths < 0 ? "-" : "", magnitude / 10, magnitude % 10);
}

static void forecast_temperature(char *s, size_t n, int16_t tenths)
{
    if (tenths == INT16_MIN) {
        snprintf(s, n, "--°");
        return;
    }
    char value[8];
    decimal(value, sizeof(value), tenths);
    snprintf(s, n, "%s°", value);
}

static void forecast_strip(struct strip *f, const forecast_t *forecast)
{
	const int cell = (PANEL_WIDTH - 5) / FORECAST_COUNT;
	for (int i = 0; i < 5; i++) {
		int x = 3 + cell * i;
		if (x >= f->right || x + cell <= f->left)
			continue;
		if (i)
			bar(f, x, 34, 2, 40);
		const forecast_point_t *point = &forecast->points[i];
		if (point->minute) {
			unsigned minute = point->minute - 1;
			char hour[12], temp[12], rain[12];
			snprintf(hour, sizeof(hour), "%02u:%02u", minute / 60, minute % 60);
			text(f, x + (cell - text(NULL, 0, 0, hour, 1)) / 2, 31, hour, 1);
			forecast_temperature(temp, sizeof(temp), point->temperature);
			format_rain(rain, sizeof(rain), point->rain);
			int widest = text(NULL, 0, 0, temp, 1);
			int rain_width = text(NULL, 0, 0, rain, 1) + 14;
			if (rain_width > widest)
				widest = rain_width;
			int start = x + cell - (PANEL_WIDTH == 400 ? 3 : 4) - widest;
			if (start > x + 34)
				start = x + 34;
			weather_icon(f, start - 26, 47, point->condition);
			text(f, start, 48, temp, 1);
			unsigned width = text(f, start, 65, rain, 1);
			for (int m = 0; m < 2; m++) {
				int left = start + width + 3 + 6 * m;
				bar(f, left, 67, 5, 1);
				for (int j = 0; j < 5; j += 2)
					bar(f, left + j, 68, 1, 4);
			}
			continue;
		}
		sprite(f, x + (cell - hour_missing.w) / 2, 31, hour_missing);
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

// Compact axis labels leave room for negative temperatures.
static void axis_label(struct strip *f, int right, int y, int value, bool fraction)
{
    static const uint16_t glyph[] = {
        0x7b6f, 0x2c97, 0x73e7, 0x73cf, 0x5bc9, 0x79cf, 0x79ef, 0x7249, 0x7bef, 0x7bcf
    };
    char s[sizeof("-214748364.8")];
    if (fraction) decimal(s, sizeof(s), value);
    else snprintf(s, sizeof(s), "%d", value / 10);
    for (int i = strlen(s) - 1; i >= 0; --i) {
        if (s[i] == '.') {
            bar(f, --right, y + 5, 1, 2);
            --right;
            continue;
        }
        unsigned bits = s[i] == '-' ? 0x1c0 : glyph[s[i] - '0'];
        right -= 3;
        for (int j = 0; j < 7; ++j) {
            for (int k = 0; k < 3; ++k) {
                if (bits & (0x4000 >> (3 * ((j * 5 + 2) / 7) + k))) {
                    pixel(f, right + k, y + j);
                }
            }
        }
        --right;
    }
}

static void chart_draw(struct strip *f, const chart_t *c, int metric)
{
    plot_t p = plots[metric];
    bar(f, p.x - 2, p.y, 1, p.height);
    if (metric == PRESSURE) {
        const sprite_t labels[] = {ago24, ago18, ago12, ago6, now_label};
        int baseline = p.y + p.height + 1;
        bar(f, p.x - 2, baseline, p.width + 2, 2);
        for (int i = 0; i <= 4; ++i) {
            int x = p.x + i * (p.width - 1) / 4;
            sprite(f, x - labels[i].w / 2, baseline + 3, labels[i]);
            if (i) {
                for (int y = p.y + 2; y < baseline; y += 4) bar(f, x, y, 1, 1);
            }
        }
    }
    if (c->high == c->low) {
        sprite(f, p.x + (p.width - dashes.w) / 2, p.y + (p.height - dashes.h) / 2, dashes);
        return;
    }
    bool fraction = metric == IN_TEMP || metric == OUT_TEMP;
    axis_label(f, p.x - 5, p.y, c->high, fraction);
    axis_label(f, p.x - 5, p.y + p.height - 7, c->low, fraction);
    int last_x = 0, last_y = 0;
    for (int i = 0; i < SLOTS; ++i) {
        if (c->y[i] == UINT8_MAX) {
            last_x = 0;
            continue;
        }
        int x = p.x + (i + 1) * p.width / SLOTS - 1;
        int y = p.y + c->y[i];
        if (last_x) {
            int dx = x - last_x, dy = y - last_y;
            int steps = dx > abs(dy) ? dx : abs(dy);
            for (int j = 1; j < steps; ++j) {
                bar(f, last_x + dx * j / steps, last_y + dy * j / steps, 1, 2);
            }
        }
        bar(f, x, y, 1, 2);
        last_x = x;
        last_y = y;
    }
}

static void header(struct strip *f, const struct screen *s)
{
	if (s->ota) {
		static const uint16_t arrow[] = {
			0x03c0, 0x0ff0, 0x1c38, 0x381c, 0x300c, 0x000e, 0x0006, 0x6006,
			0x6006, 0x700e, 0x300c, 0x381c, 0x1c38, 0x0ff0, 0x03c0,
		};
		for (unsigned y = 0; y < 15; y++)
			for (unsigned x = 0; x < 16; x++)
				if (arrow[y] & (0x8000 >> x))
					pixel(f, 8 + x, 4 + y);
		for (int i = 0; i < 6; i++)
			bar(f, 8, 4 + i, i + 1, 1);
		text(f, 30, 4, "OTA", 2);
	} else if (s->clock[0]) {
		text(f, 8, 4, s->clock, 2);
	} else {
		/* The original date-only header uses the full space left of the battery. */
		if (s->date[0]) {
			int scale = text(NULL, 0, 0, s->date, 2) > 344 ? 1 : 2;
			text(f, 8, scale == 2 ? 4 : 8, s->date, scale);
		} else {
			sprite(f, 8, 4, date_missing);
		}
		return;
	}
	/* Reserve the same space for the clock and OTA indicator. */
	const int left = 88, right = PANEL_WIDTH - 46;
	if (s->date[0]) {
		int scale = 2;
		int width = text(NULL, 0, 0, s->date, scale);
		if (width > right - left) {
			scale = 1;
			width = text(NULL, 0, 0, s->date, scale);
		}
		text(f, (left + right - width) / 2, scale == 2 ? 4 : 8, s->date, scale);
	} else {
		sprite(f, (left + right - date_missing.w) / 2, 4, date_missing);
	}
}

#if PANEL_PARTIAL
/* Only the top 24 rows can change on a preserved-frame update. */
static void render_header(const void *context, unsigned x, unsigned count, uint8_t *out)
{
	const struct screen *s = context;
	struct strip strip = {x, x + count, out};

	memset(out, 0xff, count * COLUMN_BYTES);
	header(&strip, s);
	if (s->inverted)
		for (unsigned i = 0; i < count * COLUMN_BYTES; i++)
			out[i] = ~out[i];
}
#endif

#ifdef FROSTBEE_SSD1683
static void measurement_column(struct strip *f, int x, sprite_t title,
                               const char *temperature, const char *humidity, unsigned stale)
{
	sprite(f, x + 10, 84, title);
	sprite(f, x + 6, 112, inside_temp);
	sprite(f, x + 4, 176, inside_rh);
	number(f, x + 31, 113, 69, 32, temperature, celsius);
	number(f, x + 31, 177, 69, 32, humidity, percent);
	bar(f, x + 4, 158, 191, 2);
	if (stale & OUTSIDE_TEMPERATURE)
		sprite(f, x + 90, 86, hourglass);
	if (stale & OUTSIDE_HUMIDITY)
		sprite(f, x + 90, 162, hourglass);
}

static void measurements(struct strip *f, const struct screen *s)
{
	bar(f, 199, 88, 2, 135);
	bar(f, 4, 226, 392, 2);
	measurement_column(f, 0, inside_title, s->temperature, s->humidity,
			   s->stale ? OUTSIDE_TEMPERATURE | OUTSIDE_HUMIDITY : 0);
	measurement_column(f, 200, outside_title, s->outside_temp, s->outside_rh, s->outside_stale);
	sprite(f, 5, 230, gauge);
	text(f, 34, 233, "Ciśnienie", 2);
	number(f, 158, 231, 84, 18, s->pressure, hpa);
	if (s->stale)
		sprite(f, 248, 234, hourglass);
}
#else
static void measurements(struct strip *f, const struct screen *s)
{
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
	if (s->stale) {
		sprite(f, 94, 86, hourglass);
		sprite(f, 321, 177, hourglass);
	}
	if (s->outside_stale & OUTSIDE_TEMPERATURE)
		sprite(f, 297, 112, hourglass);
	if (s->outside_stale & OUTSIDE_HUMIDITY)
		sprite(f, 297, 147, hourglass);
	number(f, 31, 116, 69, 32, s->temperature, celsius);
	number(f, 31, 186, 69, 32, s->humidity, percent);
	number(f, 228, 105, 69, 26, s->outside_temp, small_celsius);
	number(f, 228, 140, 69, 26, s->outside_rh, small_percent);
	number(f, 233, 174, 84, 18, s->pressure, hpa);
}
#endif

static void render_strip(const void *context, unsigned x, unsigned count, uint8_t *out)
{
	const struct screen *s = context;
	struct strip strip = {x, x + count, out};
	struct strip *f = &strip;
	memset(out, 0xff, count * COLUMN_BYTES);
	bar(f, 4, 24, PANEL_WIDTH - 8, 2);
	bar(f, 4, 82, PANEL_WIDTH - 8, 2);
	measurements(f, s);
	header(f, s);
	sprite(f, PANEL_WIDTH - 40, 4, battery_icon);
	if (s->charge_width == BATTERY_UNAVAILABLE)
		sprite(f, PANEL_WIDTH - 23, 8, unknown_charge);
	else
		bar(f, PANEL_WIDTH - 8 - s->charge_width, 8, s->charge_width, 7);
	forecast_strip(f, &s->forecast);
	const int trend_y = PANEL_HEIGHT - 61;
	int change = s->charts.pressure_change;
	if (change == INT16_MIN || !s->charts.metric[PRESSURE].high) {
		sprite(f, PANEL_WIDTH - 4 - trend_missing.w, trend_y, trend_missing);
	} else {
		char trend[24];
		snprintf(trend, sizeof(trend), "%c%d.%d hPa/24h",
			 change < 0 ? '-' : '+', abs(change) / 10, abs(change) % 10);
		text(f, PANEL_WIDTH - 4 - text(NULL, 0, 0, trend, 1), trend_y, trend, 1);
	}
	for (int i = 0; i < METRICS; i++)
		chart_draw(f, &s->charts.metric[i], i);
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
#if PANEL_PARTIAL
	uint16_t partial_count;
#endif
};

static int display_update(struct display_state *state, struct weather values)
{
	struct screen next;

	if (state->valid && (values.ota || values.header_only)) {
		/* Preserve the actual last frame, including a deferred theme. */
		next = state->visible;
		next.ota = values.ota;
		if (!next.ota)
			format_header(&next, values);
	} else {
		format_screen(&next, values);
	}
	if (!values.force && state->valid && !memcmp(&next, &state->visible, sizeof(next))) {
#if defined(FROSTBEE_SSD1683) && defined(CONFIG_LOG)
		LOG_INF("WD2 unchanged minute=%u", values.minute);
#endif
		return 0;
	}
#if PANEL_PARTIAL
	bool partial = state->valid && state->visible.inverted == next.inverted &&
		       (!values.limit || state->partial_count < values.limit);
	bool preserved = values.ota || values.header_only;
	bool clock_only = preserved && !next.ota && !state->visible.ota &&
			  next.clock[0] && state->visible.clock[0] &&
			  !strcmp(next.date, state->visible.date);
	int rc = panel_refresh(render_strip, &next, partial ? &state->visible : NULL,
			       preserved ? render_header : NULL,
			       clock_only ? 88 : preserved ? PANEL_WIDTH - 40 : PANEL_WIDTH);
	if (partial && rc < 0) {
		partial = false;
		rc = panel_refresh(render_strip, &next, NULL, NULL, PANEL_WIDTH);
	}
#else
#ifdef CONFIG_LOG
	LOG_INF("WD2 minute=%u header=%d fast full", values.minute, values.header_only);
#endif
	int rc = panel_refresh(render_strip, &next, NULL, NULL, PANEL_WIDTH);
#endif

	/* Even a shutdown failure can leave a different image on the glass. */
	state->valid = rc == 0;
	if (state->valid) {
		state->visible = next;
#if PANEL_PARTIAL
		if (!partial)
			state->partial_count = 0;
		else if (state->partial_count < UINT16_MAX)
			state->partial_count++;
#endif
	}
	return rc;
}
