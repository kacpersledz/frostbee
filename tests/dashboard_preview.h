// SPDX-License-Identifier: MIT
#include <stdio.h>

/* Host only. Decode the same bottom-first columns sent over SPI. */
static void preview(const char *dir, const char *name, const uint8_t *frame, int height)
{
	if (!dir)
		return;
	char path[1024];
	int len = snprintf(path, sizeof(path), "%s/%s.pbm", dir, name);
	assert(len > 0 && (size_t)len < sizeof(path));
	FILE *file = fopen(path, "wb");
	assert(file);
	fprintf(file, "P4\n%d %d\n", PANEL_WIDTH, height);
	for (int y = 0; y < height; y++) {
		int bit = PANEL_HEIGHT - 1 - y;
		unsigned byte = 0;
		for (int x = 0; x < PANEL_WIDTH; x++) {
			byte = (byte << 1) |
			       !(frame[x * COLUMN_BYTES + bit / 8] & (0x80 >> (bit % 8)));
			if (x % 8 == 7)
				fputc(byte & 255, file);
		}
	}
	assert(!ferror(file));
	assert(fclose(file) == 0);
}

static bool ink(const uint8_t *frame, int x, int y)
{
	int bit = PANEL_HEIGHT - 1 - y;
	return !(frame[x * COLUMN_BYTES + bit / 8] & (0x80 >> (bit % 8)));
}

static void test_formatting(void)
{
	static const struct {
		int16_t raw;
		const char *text;
	} temperatures[] = {
		{-4000, "-40.0"}, {-1235, "-12.4"}, {-5, "-0.1"}, {-4, "0.0"},
		{0, "0.0"}, {4, "0.0"}, {5, "0.1"}, {8500, "85.0"},
	};
	struct weather w = {0, 0, 300, 0, ENV_VALID, false};
	struct screen s;
	for (unsigned i = 0; i < sizeof(temperatures) / sizeof(temperatures[0]); ++i) {
		w.temperature = temperatures[i].raw;
		memset(&s, 0xff, sizeof(s));
		format_screen(&s, w);
		assert(!strcmp(s.temperature, temperatures[i].text));
		assert(!strcmp(s.humidity, "0") && !strcmp(s.pressure, "300"));
		assert(!s.charge_width);
	}
	w.pressure = 1100;
	w.humidity = 10000;
	w.battery = 200;
	format_screen(&s, w);
	assert(!strcmp(s.humidity, "100") && !strcmp(s.pressure, "1100"));
	assert(s.charge_width == 24);
	w.humidity = 9950;
	w.battery = 1;
	format_screen(&s, w);
	assert(!strcmp(s.humidity, "100") && s.charge_width == 1);
	w.battery = 201;
	format_screen(&s, w);
	assert(s.charge_width == BATTERY_UNAVAILABLE && !strcmp(s.temperature, "85.0"));

	const struct weather invalid[] = {
		{-4001, 0, 300, 0, ENV_VALID, false},
		{8501, 0, 300, 0, ENV_VALID, false},
		{0, 10001, 300, 0, ENV_VALID, false},
		{0, 0, 299, 0, ENV_VALID, false},
		{0, 0, 1101, 0, ENV_VALID, false},
		{INT16_MIN, UINT16_MAX, INT16_MIN, 0, ENV_STALE, false},
		{0, 0, 300, 0, UINT8_MAX, false},
	};
	for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
		format_screen(&s, invalid[i]);
		assert(!strcmp(s.temperature, "--") && !strcmp(s.humidity, "--"));
		assert(!strcmp(s.pressure, "--") && !s.stale);
	}
}

/* Compare a complete packed asset with its decoded panel region. */
static void expect_sprite(const uint8_t *frame, int x, int y, sprite_t asset, bool inverted)
{
	for (int i = 0; i < asset.w * asset.h; ++i) {
		bool bit = asset.bits[i / 8] & (0x80 >> (i % 8));
		assert(ink(frame, x + i % asset.w, y + i / asset.w) == (bit != inverted));
	}
}

static void test_content(const uint8_t *frame, const struct screen *s)
{
	bool dark = s->inverted;
	expect_sprite(frame, 10, 84, inside_title, dark);
	expect_sprite(frame, 210, 84, outside_title, dark);
#ifdef FROSTBEE_SSD1683
	expect_sprite(frame, 15, 288, ago24, dark);
	expect_sprite(frame, 371, 288, now_label, dark);
	expect_sprite(frame, 323, 239, trend_missing, dark);
	for (int i = 0; i < 5; i++)
		expect_sprite(frame, 26 + i * 79, 31, hour_missing, dark);
	if (s->stale)
		expect_sprite(frame, 248, 234, hourglass, dark);
#else
	expect_sprite(frame, 221, 230, ago24, dark);
	expect_sprite(frame, 388, 230, now_label, dark);
	expect_sprite(frame, 153, 120, dashes, dark);
	expect_sprite(frame, 153, 197, dashes, dark);
	expect_sprite(frame, 361, 106, dashes, dark);
	expect_sprite(frame, 361, 149, dashes, dark);
	assert(ink(frame, 309, 210) != dark && ink(frame, 321, 210) != dark);
	expect_sprite(frame, 339, 179, trend_missing, dark);
	for (int i = 0; i < 5; i++) {
		expect_sprite(frame, 27 + i * 82, 31, hour_missing, dark);
		expect_sprite(frame, 37 + i * 82, 48, temp_missing, dark);
	}
	if (s->stale) {
		expect_sprite(frame, 94, 86, hourglass, dark);
		expect_sprite(frame, 321, 177, hourglass, dark);
	} else {
		assert(ink(frame, 94, 86) == dark && ink(frame, 321, 177) == dark);
	}
	if (s->charge_width == BATTERY_UNAVAILABLE) {
		expect_sprite(frame, 393, 8, unknown_charge, dark);
	} else {
		for (int x = 384; x < 408; ++x)
			assert(ink(frame, x, 11) == ((x >= 408 - s->charge_width) != dark));
	}
	if (!strcmp(s->temperature, "-40.0")) {
		assert(ink(frame, 31, 132) != dark);
		expect_sprite(frame, 84, 120, celsius, dark);
	}
	if (!strcmp(s->humidity, "100"))
		expect_sprite(frame, 80, 191, percent, dark);
	if (!strcmp(s->pressure, "1100"))
		expect_sprite(frame, 287, 175, hpa, dark);
#endif
}

static void test_populated(const char *dir)
{
	struct weather w = {
		.temperature = 2156, .humidity = 4732, .pressure = 1013, .battery = 152,
		.environment = ENV_VALID, .date = {3, 8, 5}, .minute = 8 * 60 + 35,
		.outside = {-312, 8120, 3},
		.forecast = {{
			{541, 0, -32, 1}, {661, 0, 14, 3}, {781, 0, 42, 4},
			{901, 4, 33, 5}, {1021, 12, 12, 6},
		}},
	};
	measurements_t h = {0};
	for (int i = 0; i <= SLOTS; i++) {
		measurement_t local = {2000 + i * 3 + i % 8 * 9, 10090 + i + i % 7, 5200 - i * 10};
		outside_t out = {-650 + i * 7, 7600 + i * 11, 3};
		history_record(&h, i * SLOT_SECONDS, &local, i == 17 ? (outside_t){0} : out);
	}
	chart_prepare(&w.charts, &h);
	const forecast_t forecast = w.forecast;
	const char *names[] = {"normal", "dark", "long-date", "ota", "ota-dark", "no-forecast",
			       "stale-outside", "clock", "clock-dark", "stale-temp", "stale-rh",
			       "battery-full", "battery-half", "battery-empty", "battery-unknown"};
	uint8_t frame[PANEL_WIDTH * COLUMN_BYTES], previous[sizeof(frame)];
	for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++) {
		w.inverted = i == 1 || i == 4 || i == 8;
		w.clock_enabled = i >= 7;
		w.ota = i == 3 || i == 4;
		w.outside_stale = i == 6 ? 3 : i == 9 ? 1 : i == 10 ? 2 : 0;
		if (i >= 11)
			w.battery = (uint8_t[]){200, 100, 0, BATTERY_UNAVAILABLE}[i - 11];
		if (i >= 2)
			w.date = (calendar_date_t){1, 28, 10};
		w.forecast = i == 5 || i == 6 ? (forecast_t){0} : forecast;
		struct screen s;
		format_screen(&s, w);
		assert(!strcmp(s.clock, w.clock_enabled ? "08:35" : ""));
		if (i >= 2)
			assert(!strcmp(s.date, "poniedziałek, 28 października"));
		for (int x = 0; x < PANEL_WIDTH; x += 16)
			render_strip(&s, x, 16, frame + x * COLUMN_BYTES);
		if (i == 1 || i == 4 || i == 8)
			for (unsigned j = 0; j < sizeof(frame); j++)
				assert((frame[j] ^ previous[j]) == 255);
		if (i == 3)
			for (int x = 0; x < PANEL_WIDTH; x++)
				assert(!memcmp(frame + x * COLUMN_BYTES, previous + x * COLUMN_BYTES,
					       COLUMN_BYTES - 3));
		if (w.outside_stale & 1)
			expect_sprite(frame, PANEL_WIDTH == 416 ? 297 : 290, PANEL_WIDTH == 416 ? 112 : 86, hourglass, false);
		if (w.outside_stale & 2)
			expect_sprite(frame, PANEL_WIDTH == 416 ? 297 : 290, PANEL_WIDTH == 416 ? 147 : 162, hourglass, false);
		if (i == 5)
			expect_sprite(frame, PANEL_WIDTH == 416 ? 27 : 26, 31, hour_missing, false);
		preview(dir, names[i], frame, PANEL_HEIGHT);
		memcpy(previous, frame, sizeof(frame));
	}
	w.outside.available = 0;
	w.battery = 12;
	w.clock_enabled = false;
	struct screen missing;
	format_screen(&missing, w);
	render_strip(&missing, 0, PANEL_WIDTH, frame);
	preview(dir, "no-outside", frame, PANEL_HEIGHT);
#ifdef FROSTBEE_SSD1683
	w.outside = (outside_t){-27315, 10000, 3};
	w.outside_stale = 3;
	w.charts.metric[OUT_TEMP].high = -2700;
	w.charts.metric[OUT_TEMP].low = -2740;
	for (unsigned i = 0; i < FORECAST_COUNT; i++)
		w.forecast.points[i] = (forecast_point_t){1440, 9999, -1269, 6};
	format_screen(&missing, w);
	render_strip(&missing, 0, PANEL_WIDTH, frame);
	expect_sprite(frame, 290, 86, hourglass, false);
	for (int i = 1; i < FORECAST_COUNT; i++)
		for (int y = 47; y < 72; y++)
			assert(!ink(frame, 3 + i * 79 + 2, y));
	preview(dir, "extremes", frame, PANEL_HEIGHT);
#endif
}

static void test_dashboard(const char *dir)
{
	test_formatting();

	static const struct {
		const char *name;
		struct weather sample;
	} cases[] = {
	    {"normal", {2156, 4732, 1013, 152, ENV_VALID, false}},
	    {"dark", {2156, 4732, 1013, 152, ENV_VALID, true}},
	    {"stale", {2156, 4732, 1013, 152, ENV_STALE, false}},
	    {"stale-dark", {2156, 4732, 1013, 152, ENV_STALE, true}},
	    {"minimum", {-4000, 0, 300, 0, ENV_VALID, false}},
	    {"maximum", {8500, 10000, 1100, 200, ENV_VALID, false}},
	    {"missing", {0, 0, 0, 152, ENV_UNAVAILABLE, false}},
	    {"low", {-1235, 9999, 987, 12, ENV_VALID, false}},
	    {"unknown", {2156, 4732, 1013, BATTERY_UNAVAILABLE, ENV_VALID, false}},
	};
	uint8_t frame[PANEL_WIDTH * COLUMN_BYTES], part[16 * COLUMN_BYTES];
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct screen s;
		format_screen(&s, cases[i].sample);
		if (cases[i].sample.environment == ENV_UNAVAILABLE) {
			assert(!strcmp(s.temperature, "--") && !strcmp(s.humidity, "--") &&
			       !strcmp(s.pressure, "--"));
		}
		for (int x = 0; x < PANEL_WIDTH; x += 16) {
			render_strip(&s, x, 16, part);
			if (s.inverted) {
				for (unsigned j = 0; j < sizeof(part); j++)
					assert((part[j] ^ frame[x * COLUMN_BYTES + j]) == 255);
			}
			memcpy(frame + x * COLUMN_BYTES, part, sizeof(part));
		}
		for (int x = PANEL_WIDTH - 13; x >= 0; x -= 13) {
			render_strip(&s, x, 13, part);
			assert(!memcmp(part, frame + x * COLUMN_BYTES, 13 * COLUMN_BYTES));
		}
		for (int x = 0; x < PANEL_WIDTH; ++x) {
			assert(ink(frame, x, 0) == s.inverted);
			assert(ink(frame, x, PANEL_HEIGHT - 1) == s.inverted);
		}
		for (int y = 0; y < PANEL_HEIGHT; ++y) {
			assert(ink(frame, 2, y) == s.inverted);
			assert(ink(frame, PANEL_WIDTH - 3, y) == s.inverted);
		}
		assert(ink(frame, 199, 200) != s.inverted);
		if (PANEL_WIDTH == 416)
			assert(ink(frame, 315, 210) == s.inverted);
		test_content(frame, &s);
		preview(dir, cases[i].name, frame, PANEL_HEIGHT);
	}
	memset(frame, 255, sizeof(frame));
	struct strip strip = {0, PANEL_WIDTH, frame};
	static const int pixels[] = {26, 40, 51, 37, 28, 32, 42, 52, 35, 43, 40, 39, 42, 41, 42, 42};
	for (int i = 0; i < 16; i++) {
		int x = 14 + (PANEL_WIDTH / 8) * (i % 8), y = 10 + 44 * (i / 8);
		weather_icon(&strip, x, y, i);
		int count = 0;
		for (int j = 0; j < 24; ++j)
			for (int k = 0; k < 24; ++k)
				count += ink(frame, x + j, y + k);
		assert(count == 4 * pixels[i]);
	}
	/* The moon opens to the upper right, with a continuous lower arc. */
	assert(ink(frame, 14 + PANEL_WIDTH / 4 + 4, 10 + 8));
	assert(!ink(frame, 14 + PANEL_WIDTH / 4 + 16, 10 + 8));
	for (int x = 6; x < 24; ++x)
		assert(ink(frame, 14 + PANEL_WIDTH / 4 + x, 10 + 14));
	preview(dir, "icons", frame, 88);
	test_populated(dir);

	/* An unknown code must select the question mark. */
	weather_icon(&strip, 14, 100, UINT8_MAX);
	for (int y = 0; y < 24; ++y)
		for (int x = 14; x < 38; ++x)
			assert(ink(frame, x, 100 + y) == ink(frame, x, 10 + y));
	/* Malformed characters cannot index the numeral table. */
	number(&strip, 31, 130, 69, 32, "/:", celsius);
	for (int x = 31; x < 70; ++x)
		for (int y = 130; y < 162; ++y)
			assert(!ink(frame, x, y));
}
