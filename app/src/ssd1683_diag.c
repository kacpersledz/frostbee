// SPDX-License-Identifier: MIT
// Standalone WD_2 bench image. Coordinates are native controller pixels.
#define BUSY_TIMEOUT_MS 30000
#include "panel_bus.h"
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/crc.h>
LOG_MODULE_REGISTER(ssd1683_diag, LOG_LEVEL_INF);

enum pattern { LEFT, RIGHT, CENTER, WHITE, NO_RED };
static uint8_t frame[300][50];

static int reg(uint8_t op, uint8_t *data, size_t n)
{
	TRY(command(op));
	return send_bytes(true, data, n);
}

#define WRITE(op, ...) TRY(reg(op, (uint8_t[]){__VA_ARGS__}, sizeof((uint8_t[]){__VA_ARGS__})))

static int area(bool window)
{
	// Full width, with both rectangles inside rows 80..219.
	WRITE(0x11, 3);
	WRITE(0x44, 0, 49);
	WRITE(0x45, window ? 80 : 0, 0, window ? 219 : 43, window ? 0 : 1);
	WRITE(0x4e, 0);
	WRITE(0x4f, window ? 80 : 0, 0);
	return 0;
}

static int init_panel(void)
{
	LOG_INF("RESET high/low/high 10 ms each, SWRESET 12");
	k_msleep(10);
	TRY(gpio_pin_set_dt(&reset, 1));
	k_msleep(10);
	TRY(gpio_pin_set_dt(&reset, 0));
	k_msleep(10);
	TRY(wait_ready(false));
	TRY(command(0x12));
	k_msleep(10);
	TRY(wait_ready(false));
	LOG_INF("init 01=2b0100 3c=05 18=80 internal sensor, 11=03 X0..49 Y0..299");
	WRITE(1, 0x2b, 1, 0);
	WRITE(0x3c, 5);
	WRITE(0x18, 0x80);
	return area(false);
}

static int plane(uint8_t op, enum pattern p, bool window)
{
	static const int x[] = {3, 35, 19};
	memset(frame, p == NO_RED ? 0 : 0xff, sizeof(frame));
	if (p <= CENTER) {
		for (int y = 90; y < 210; y++)
			memset(&frame[y][x[p]], 0, 12);
	}
	uint8_t *data = frame[window ? 80 : 0];
	size_t n = window ? 140 * 50 : sizeof(frame);
	TRY(area(window));
	LOG_INF("RAM %02x X0..49 Y%s %u bytes TX crc32=%08x", op,
		window ? "80..219" : "0..299", (unsigned)n, crc32_ieee(data, n));
	return reg(op, data, n);
}

static int activate(uint8_t value, bool display)
{
	TRY(wait_ready(false));
	WRITE(0x22, value);
	int level = gpio_pin_get_dt(&busy);
	LOG_INF("22=%02x -> 20 BUSY before=%d", value, level);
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
		LOG_INF("BUSY asserted @%u ms", asserted);
		int result = wait_ready(false);
		if (result) {
			LOG_ERR("BUSY completion error/timeout rc=%d elapsed=%u ms", result,
				k_uptime_get_32() - start);
			return result;
		}
		LOG_INF("BUSY deasserted @%u ms, high=%u ms", k_uptime_get_32(),
			k_uptime_get_32() - asserted);
	} else if (display) {
		LOG_ERR("BUSY assertion timeout");
		return -ETIMEDOUT;
	} else {
		LOG_INF("short operation BUSY pulse unobserved, idle @%u ms", k_uptime_get_32());
	}
	LOG_INF("activation %02x duration=%u ms", value, k_uptime_get_32() - start);
	return 0;
}

#ifndef SSD1683_FAST_FULL
static int power_off(void)
{
	LOG_INF("analog and clock off (GxEPD2 PowerOff)");
	int result = activate(0xc3, false);
	LOG_INF("analog off rc=%d", result);
	return result;
}

#endif

static int deep_sleep(void)
{
	LOG_INF("deep sleep 10=03");
	WRITE(0x10, 3);
	k_msleep(100);
	return 0;
}

#ifdef SSD1683_FAST_FULL
#include "ssd1683_fast_full.h"
#else
static int full(enum pattern p, bool fast)
{
	TRY(init_panel());
	TRY(plane(0x24, p, false));
	TRY(plane(0x26, NO_RED, false));
	if (!fast)
		return activate(0xf7, true);

	// GDEY042Z98 _Update_Full, SSD1683 rev 1 pp. 27,29.
	LOG_INF("1a=5a00 OTP temperature selector, 91 load then c7 display");
	WRITE(0x1a, 0x5a, 0);
	TRY(activate(0x91, false));
	k_msleep(2);
	return activate(0xc7, true);
}

static int baseline(void)
{
	TRY(full(LEFT, false));
	// Adapt the example's FF/FF clear to a nonblank initial window.
	TRY(plane(0x24, WHITE, false));
	TRY(plane(0x26, WHITE, false));
	TRY(plane(0x24, LEFT, true));
	return plane(0x26, LEFT, true);
}

static int move_rect(enum pattern p, bool window)
{
	TRY(plane(0x24, p, window));
	TRY(area(window));
	TRY(activate(0xdc, true));
	return plane(0x26, p, window);
}

static int after_off(void)
{
	// F7 already switched analog off. Exercise an explicit on/off cycle.
	LOG_INF("analog on");
	TRY(activate(0xc0, false));
	TRY(power_off());
	k_msleep(500);
	return move_rect(RIGHT, true);
}

static int after_sleep(void)
{
	TRY(deep_sleep());
	TRY(init_panel());
	// DC does not sample temperature. Use an explicit room-temperature bin.
	LOG_INF("1a=19 room temperature assumption 25 C");
	WRITE(0x1a, 0x19);
	TRY(plane(0x26, LEFT, false));
	return move_rect(RIGHT, false);
}

static int inspect(const char *label, uint32_t start, int result)
{
	LOG_INF("%s duration=%u ms rc=%d %s, inspect 15 s", label,
		k_uptime_get_32() - start, result, result == -ETIMEDOUT ? "TIMEOUT" : "");
	k_sleep(K_SECONDS(15));
	return result;
}

#define STEP(label, expr) ({ LOG_INF("%s", label); uint32_t t0 = k_uptime_get_32(); \
			     inspect(label, t0, (expr)); })

static int refresh(panel_source render, const void *context, const void *previous,
		   panel_source header, unsigned scan_width)
{
	ARG_UNUSED(reset_panel);
	ARG_UNUSED(operate);
	int failures = 0;
	if (STEP("T1 F7 LEFT", baseline()) ||
	    STEP("T2a DC RIGHT", move_rect(RIGHT, true)) ||
	    STEP("T2b DC CENTER", move_rect(CENTER, true)))
		failures++;
	if (power_off())
		failures++;
	if (STEP("T3 baseline F7 LEFT", baseline()) ||
	    STEP("T3 analog cycle DC RIGHT", after_off()))
		failures++;
	if (power_off())
		failures++;
	if (STEP("T4 baseline F7 LEFT", full(LEFT, false)) ||
	    STEP("T4 wake DC RIGHT", after_sleep()))
		failures++;
	if (power_off())
		failures++;
	if (STEP("T5 fast full CENTER", full(CENTER, true)))
		failures++;

	LOG_INF("Recovery F7 WHITE");
	int rc = full(WHITE, false);
	LOG_INF("Recovery rc=%d", rc);
	if (rc) {
		int reset_rc = reset_panel();
		LOG_INF("fallback hardware reset rc=%d", reset_rc);
	}
	int sleep_rc = deep_sleep();
	LOG_INF("sleep rc=%d failed groups=%d", sleep_rc, failures);
	return rc ? rc : sleep_rc ? sleep_rc : failures ? -EIO : 0;
}

#endif

int main(void)
{
	const struct device *cdc = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
	uint32_t dtr = 0;
	for (int i = 0; i < 300 && !dtr; i++) {
		if (device_is_ready(cdc))
			uart_line_ctrl_get(cdc, UART_LINE_CTRL_DTR, &dtr);
		k_msleep(100);
	}
	k_sleep(K_SECONDS(5));
	LOG_INF("SSD1683 DIAGNOSTIC FBE_WD_2 DEV DTR=%u, verify all images visually", dtr);
	uint32_t start = k_uptime_get_32();
	int rc = panel_refresh(NULL, NULL, NULL, NULL, 0);
	LOG_INF("Diagnostic complete rc=%d total=%u ms, no repeat", rc, k_uptime_get_32() - start);
	return 0;
}
