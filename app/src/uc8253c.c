// SPDX-License-Identifier: MIT
// WeAct 370BW monochrome OTP sequence.
#define BUSY_TIMEOUT_MS 5000
#include "panel_bus.h"

static int deep_sleep(void)
{
	uint8_t key = 0xa5;

	TRY(command(0x07));
	TRY(send_bytes(true, &key, 1));
	return gpio_pin_set_dt(&dc, 0);
}

static int update(panel_source render, const void *context, const void *previous,
		  panel_source header, unsigned scan_width)
{
	uint8_t psr[] = {0x1f, 0x0d};
	uint8_t resolution[] = {240, 1, 160};
	uint8_t cdi = 0x97;
	enum { WIDTH = 32 };
	uint8_t strip[WIDTH * COLUMN_BYTES];
	/* One synchronous display consumer. Keep the second strip off its stack. */
	static uint8_t next[sizeof(strip)];
	unsigned first = PANEL_WIDTH, end = 0, low = COLUMN_BYTES, high = 0;

	BUILD_ASSERT(PANEL_WIDTH == 416 && PANEL_HEIGHT == 240);
	TRY(command(0x00));
	TRY(send_bytes(true, psr, sizeof(psr)));
	TRY(command(0x61));
	TRY(send_bytes(true, resolution, sizeof(resolution)));
	TRY(command(0x50));
	TRY(send_bytes(true, &cdi, 1));

	/* Deep sleep invalidates RAM. Initialize OLD and NEW identically. */
	for (int plane = 0; plane < 2; ++plane) {
		TRY(command(plane ? 0x13 : 0x10));
		for (unsigned x = 0; x < PANEL_WIDTH; x += WIDTH) {
			render(previous ? previous : context, x, WIDTH, strip);
			TRY(send_bytes(true, strip, sizeof(strip)));
			/* Compare during NEW restoration while the previous strip is live. */
			if (!previous || !plane || x >= scan_width)
				continue;
			if (header)
				header(context, x, WIDTH, next);
			else
				render(context, x, WIDTH, next);
			for (unsigned i = 0; i < sizeof(strip); i++) {
				if (header && (x + i / COLUMN_BYTES >= scan_width ||
					       i % COLUMN_BYTES < COLUMN_BYTES - 3))
					continue;
				if (next[i] == strip[i])
					continue;
				unsigned col = x + i / COLUMN_BYTES;
				unsigned bank = i % COLUMN_BYTES;
				if (first > col)
					first = col;
				end = col + 1;
				if (low > bank)
					low = bank;
				if (high <= bank)
					high = bank + 1;
			}
		}
	}
	if (previous) {
		/* Forced draws can match, and each end must exceed its start. */
		if (!end) {
			first = low = 0;
			end = PANEL_WIDTH;
			high = COLUMN_BYTES;
		}
		if (end - first == 1) {
			if (end < PANEL_WIDTH)
				end++;
			else
				first--;
		}
		if (high - low == 1) {
			if (high < COLUMN_BYTES)
				high++;
			else
				low--;
		}
		uint8_t window[] = {low * 8, high * 8 - 1, first >> 8, first,
				    (end - 1) >> 8, end - 1, 1};
		uint8_t tsfix = 2, temperature = 0x6e;
		cdi = 0xd7;
		TRY(command(0xe0));
		TRY(send_bytes(true, &tsfix, 1));
		TRY(command(0xe5));
		TRY(send_bytes(true, &temperature, 1));
		TRY(command(0x50));
		TRY(send_bytes(true, &cdi, 1));
		TRY(command(0x91));
		TRY(command(0x90));
		TRY(send_bytes(true, window, sizeof(window)));
		TRY(command(0x13));
		for (unsigned x = first; x < end; x += WIDTH) {
			unsigned count = end - x < WIDTH ? end - x : WIDTH;
			unsigned banks = high - low;
			if (header && low >= COLUMN_BYTES - 3 && end <= 376)
				header(context, x, count, strip);
			else
				render(context, x, count, strip);
			for (unsigned col = 0; col < count; col++)
				memmove(strip + col * banks, strip + col * COLUMN_BYTES + low, banks);
			TRY(send_bytes(true, strip, count * banks));
		}
	}
	TRY(operate(0x04));
	TRY(operate(0x12));
	TRY(operate(0x02));
	if (previous)
		TRY(command(0x92));
	return deep_sleep();
}

static int refresh(panel_source render, const void *context, const void *previous,
		  panel_source header, unsigned scan_width)
{
	TRY(reset_panel());
	int rc = update(render, context, previous, header, scan_width);

	/* After an interrupted refresh only reset can safely recover the parser.
	 * If power-off also fails, reset to standby before trying the sleep key. */
	if (rc < 0 && reset_panel() == 0) {
		if (operate(0x02) == 0 || reset_panel() == 0) {
			(void)deep_sleep();
		}
	}
	return rc;
}
