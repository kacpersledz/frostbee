// SPDX-License-Identifier: MIT
// SSD1683 BWR, WeAct HINK-E042A07-A3 DEN 2549.
#define BUSY_TIMEOUT_MS 30000
#include "panel_bus.h"

#ifdef CONFIG_LOG
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(ssd1683, LOG_LEVEL_INF);
#define TRACE LOG_INF
#else
#define TRACE(...) ((void)0)
#endif

static int reg_write(uint8_t op, uint8_t *data, size_t len)
{
	TRY(command(op));
	return send_bytes(true, data, len);
}

#define WRITE(op, ...) TRY(reg_write(op, (uint8_t[]){__VA_ARGS__}, sizeof((uint8_t[]){__VA_ARGS__})))

// Pack eight adjacent columns in controller order. Never read the four
// unused bits after source row zero.
static uint8_t pack(const uint8_t *columns, unsigned y)
{
	unsigned bit = PANEL_HEIGHT - 1 - y;
	uint8_t byte = 0;
	for (unsigned i = 0; i < 8; i++)
		if (columns[i * COLUMN_BYTES + bit / 8] & (0x80 >> (bit % 8)))
			byte |= 0x80 >> i;
	return byte;
}

static int area(uint8_t first, uint8_t last)
{
	WRITE(0x11, 3);
	WRITE(0x44, first, last);
	WRITE(0x45, 0, 0, 43, 1);
	WRITE(0x4e, first);
	WRITE(0x4f, 0, 0);
	return 0;
}

static int init_panel(void)
{
	TRACE("RESET high/low/high 10 ms each, SWRESET 12");
	k_msleep(10);
	TRY(gpio_pin_set_dt(&reset, 1));
	k_msleep(10);
	TRY(gpio_pin_set_dt(&reset, 0));
	k_msleep(10);
	TRY(wait_ready(false));
	TRY(command(0x12));
	k_msleep(10);
	TRY(wait_ready(false));
	TRACE("init 01=2b0100 3c=05 18=80 internal sensor, 11=03 X0..49 Y0..299");
	WRITE(1, 0x2b, 1, 0);
	WRITE(0x3c, 5);
	WRITE(0x18, 0x80);
	return area(0, PANEL_WIDTH / 8 - 1);
}

static int activate(uint8_t value, bool display)
{
	TRY(wait_ready(false));
	WRITE(0x22, value);
	int level = gpio_pin_get_dt(&busy);
	TRACE("22=%02x -> 20 BUSY before=%d", value, level);
	TRY(level);
	if (level)
		return -EBUSY;
	uint32_t start = k_uptime_get_32();
	TRY(command(0x20));
	// Sample actual levels. An interrupt alone cannot prove assertion.
	do {
		level = gpio_pin_get_dt(&busy);
		TRY(level);
		if (level)
			break;
		k_usleep(50);
	} while (k_uptime_get_32() - start < (display ? 1000 : 2));
	if (level) {
		uint32_t asserted = k_uptime_get_32();
		ARG_UNUSED(asserted);
		TRACE("BUSY asserted @%u ms", asserted);
		int result = wait_ready(false);
		if (result) {
			TRACE("BUSY completion error/timeout rc=%d elapsed=%u ms", result,
				k_uptime_get_32() - start);
			return result;
		}
		TRACE("BUSY deasserted @%u ms, high=%u ms", k_uptime_get_32(),
			k_uptime_get_32() - asserted);
	} else if (display) {
		TRACE("BUSY assertion timeout");
		return -ETIMEDOUT;
	} else {
		TRACE("short operation BUSY pulse unobserved, idle @%u ms", k_uptime_get_32());
	}
	TRACE("activation %02x duration=%u ms", value, k_uptime_get_32() - start);
	return 0;
}

static int deep_sleep(void)
{
	TRACE("deep sleep 10=03");
	WRITE(0x10, 3);
	k_msleep(100);
	return 0;
}

// Replay both complete planes after every reset, including recovery.
static int update(panel_source render, const void *context, bool fast)
{
	BUILD_ASSERT(PANEL_WIDTH == 400 && PANEL_HEIGHT == 300);
	enum { WIDTH = 16, ROW_BYTES = WIDTH / 8 };
	BUILD_ASSERT(PANEL_WIDTH % WIDTH == 0);
	static uint8_t strip[PANEL_HEIGHT * ROW_BYTES];
	uint8_t columns[WIDTH * COLUMN_BYTES];

	TRY(init_panel());
	// X advances first, wrapping at the strip boundary on each row.
	for (unsigned x = 0; x < PANEL_WIDTH; x += WIDTH) {
		render(context, x, WIDTH, columns);
		for (unsigned y = 0; y < PANEL_HEIGHT; y++)
			for (unsigned i = 0; i < ROW_BYTES; i++)
				strip[y * ROW_BYTES + i] = pack(columns + i * 8 * COLUMN_BYTES, y);
		TRY(area(x / 8, x / 8 + ROW_BYTES - 1));
		TRY(reg_write(0x24, strip, sizeof(strip)));
	}
	// Restore the full window and stream zeros under one red RAM command.
	memset(strip, 0, sizeof(strip));
	TRY(area(0, PANEL_WIDTH / 8 - 1));
	TRY(command(0x26));
	for (unsigned x = 0; x < PANEL_WIDTH; x += WIDTH)
		TRY(send_bytes(true, strip, sizeof(strip)));
	if (fast) {
		WRITE(0x1a, 0x5a, 0);
		TRY(activate(0x91, false));
		k_msleep(2);
	}
	TRY(activate(fast ? 0xc7 : 0xf7, true));
	return deep_sleep();
}

static int refresh(panel_source render, const void *context, const void *previous,
		   panel_source header, unsigned scan_width)
{
	ARG_UNUSED(operate);
	ARG_UNUSED(previous);
	ARG_UNUSED(header);
	ARG_UNUSED(scan_width);

	int rc = update(render, context, true);
	if (rc < 0) {
		TRACE("fast full rc=%d, retry F7", rc);
		rc = update(render, context, false);
		if (rc < 0 && !reset_panel())
			(void)deep_sleep();
	}
	TRACE("refresh rc=%d", rc);
	return rc;
}
