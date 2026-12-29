// SPDX-License-Identifier: MIT
// WeAct 370BW monochrome OTP sequence.
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include "panel.h"
#include <string.h>

#define EPD DT_NODELABEL(epaper)
static const struct spi_dt_spec spi = SPI_DT_SPEC_GET(EPD, SPI_WORD_SET(8));
static const struct gpio_dt_spec dc = GPIO_DT_SPEC_GET(EPD, dc_gpios);
static const struct gpio_dt_spec reset = GPIO_DT_SPEC_GET(EPD, reset_gpios);
static const struct gpio_dt_spec busy = GPIO_DT_SPEC_GET(EPD, busy_gpios);

#define TRY(expr) do { int rc = (expr); if (rc < 0) return rc; } while (0)

static int send_bytes(bool data, uint8_t *bytes, size_t length)
{
	struct spi_buf buf = { .buf = bytes, .len = length };
	struct spi_buf_set tx = { .buffers = &buf, .count = 1 };

	TRY(gpio_pin_set_dt(&dc, data));
	return spi_write_dt(&spi, &tx);
}

static int command(uint8_t opcode)
{
	return send_bytes(false, &opcode, 1);
}

static K_SEM_DEFINE(edge, 0, 1);
static struct gpio_callback busy_cb;

static void busy_changed(const struct device *port, struct gpio_callback *cb,
			 gpio_port_pins_t pins)
{
	ARG_UNUSED(port);
	ARG_UNUSED(cb);
	ARG_UNUSED(pins);
	/* Both edges can coalesce before the ISR runs. Never infer the
	 * triggering edge from the pin level observed in the ISR. */
	k_sem_give(&edge);
}

static int wait_ready(bool need_edge)
{
	int64_t deadline = k_uptime_get() + 5000;

	for (;;) {
		if (!need_edge) {
			int active = gpio_pin_get_dt(&busy);

			TRY(active);
			if (!active) {
				return 0;
			}
		}
		int64_t left = deadline - k_uptime_get();

		if (left <= 0 || k_sem_take(&edge, K_MSEC(left)) != 0) {
			return -ETIMEDOUT;
		}
		need_edge = false;
	}
}

static int reset_panel(void)
{
	k_msleep(1);
	TRY(gpio_pin_set_dt(&reset, 1));
	k_msleep(2);
	TRY(gpio_pin_set_dt(&reset, 0));
	k_msleep(2);
	return wait_ready(false);
}

static int operate(uint8_t opcode)
{
	/* Start idle. A transition during the synchronous SPI transfer must
	 * count even if the whole low pulse ends before command() returns. */
	TRY(wait_ready(false));
	k_sem_reset(&edge);
	TRY(command(opcode));
	return wait_ready(true);
}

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

int panel_refresh(panel_source render, const void *context, const void *previous,
		  panel_source header, unsigned scan_width)
{
	if (!spi_is_ready_dt(&spi) || !gpio_is_ready_dt(&dc) ||
	    !gpio_is_ready_dt(&reset) || !gpio_is_ready_dt(&busy)) {
		return -ENODEV;
	}
	TRY(gpio_pin_configure_dt(&dc, GPIO_OUTPUT_INACTIVE));
	TRY(gpio_pin_configure_dt(&reset, GPIO_OUTPUT_INACTIVE));
	TRY(gpio_pin_configure_dt(&busy, GPIO_INPUT));

	gpio_init_callback(&busy_cb, busy_changed, BIT(busy.pin));
	int rc = gpio_add_callback(busy.port, &busy_cb);

	if (!rc) {
		rc = gpio_pin_interrupt_configure_dt(&busy, GPIO_INT_EDGE_BOTH);
		if (!rc) {
			rc = refresh(render, context, previous, header, scan_width);
		}
		int disable = gpio_pin_interrupt_configure_dt(&busy, GPIO_INT_DISABLE);
		int remove = gpio_remove_callback(busy.port, &busy_cb);

		if (!rc) {
			rc = disable ? disable : remove;
		}
	}

	/* nrfx disables the trigger but frees its channel only on reconfigure.
	 * Drop the DT pull-up too. Leave CS and RESET high, D/C low. */
	int release = gpio_pin_configure(busy.port, busy.pin, GPIO_DISCONNECTED);
	int idle = gpio_pin_set_dt(&dc, 0);

	if (rc) {
		return rc;
	}
	return release ? release : idle;
}
