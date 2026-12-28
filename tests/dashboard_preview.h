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

static void test_dashboard(const char *dir)
{
	static const struct {
		const char *name;
		struct weather sample;
	} cases[] = {
	    {"normal", {2156, 4732, 1013, 152, true, false}},
	    {"dark", {2156, 4732, 1013, 152, true, true}},
	    {"missing", {0, 0, 0, 152, false, false}},
	    {"low", {-1235, 9999, 987, 12, true, false}},
	    {"unknown", {2156, 4732, 1013, BATTERY_UNAVAILABLE, true, false}},
	};
	uint8_t frame[PANEL_WIDTH * COLUMN_BYTES], part[16 * COLUMN_BYTES];
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct screen s;
		format_screen(&s, cases[i].sample);
		if (!cases[i].sample.environment_valid) {
			assert(!strcmp(s.temperature, "--") && !strcmp(s.humidity, "--") &&
			       !strcmp(s.pressure, "--"));
		}
		for (int x = 0; x < PANEL_WIDTH; x += 16) {
			render_strip(&s, x, 16, part);
			if (i == 1) {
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
			assert(ink(frame, x, 239) == s.inverted);
		}
		for (int y = 0; y < PANEL_HEIGHT; ++y) {
			assert(ink(frame, 2, y) == s.inverted);
			assert(ink(frame, 413, y) == s.inverted);
		}
		assert(ink(frame, 199, 200) != s.inverted);
		assert(ink(frame, 315, 210) == s.inverted);
		preview(dir, cases[i].name, frame, PANEL_HEIGHT);
	}
	memset(frame, 255, sizeof(frame));
	struct strip strip = {0, PANEL_WIDTH, frame};
	for (int i = 0; i < 16; i++)
		weather_icon(&strip, 14 + 52 * (i % 8), 10 + 44 * (i / 8), i);
	/* The moon opens to the upper right, with a continuous lower arc. */
	assert(ink(frame, 118 + 4, 10 + 8));
	assert(!ink(frame, 118 + 16, 10 + 8));
	for (int x = 6; x < 24; ++x)
		assert(ink(frame, 118 + x, 10 + 14));
	preview(dir, "icons", frame, 88);
}
