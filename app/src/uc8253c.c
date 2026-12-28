// SPDX-License-Identifier: MIT
// WeAct 370BW OTP sequence from qxtno/espressbee-display d70b014.
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/kernel.h>
#include "panel.h"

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

/* Require a real BUSY pulse after power/refresh commands. The pull-up
 * makes a disconnected module read ready, even after a command. */
static int wait_ready(bool need_pulse)
{
	int64_t deadline = k_uptime_get() + 5000;

	do {
		int active = gpio_pin_get_dt(&busy);

		TRY(active);
		if (active) {
			need_pulse = false;
		} else if (!need_pulse) {
			return 0;
		}
		k_msleep(1);
	} while (k_uptime_get() < deadline);
	return -ETIMEDOUT;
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

static int update(panel_source render, const void *context)
{
	uint8_t psr[] = {0x1f, 0x0d};
	uint8_t resolution[] = {240, 1, 160};
	uint8_t cdi = 0x97;
	uint8_t strip[16 * COLUMN_BYTES];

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
		for (unsigned x = 0; x < PANEL_WIDTH; x += 16) {
			render(context, x, 16, strip);
			TRY(send_bytes(true, strip, sizeof(strip)));
		}
	}
	TRY(operate(0x04));
	TRY(operate(0x12));
	TRY(operate(0x02));
	return deep_sleep();
}

int panel_refresh(panel_source render, const void *context)
{
	if (!spi_is_ready_dt(&spi) || !gpio_is_ready_dt(&dc) ||
	    !gpio_is_ready_dt(&reset) || !gpio_is_ready_dt(&busy)) {
		return -ENODEV;
	}
	TRY(gpio_pin_configure_dt(&busy, GPIO_INPUT));
	TRY(gpio_pin_configure_dt(&dc, GPIO_OUTPUT_INACTIVE));
	TRY(gpio_pin_configure_dt(&reset, GPIO_OUTPUT_INACTIVE));
	TRY(reset_panel());
	int rc = update(render, context);

	/* After an interrupted refresh only reset can safely recover the parser.
	 * If power-off also fails, reset to standby before trying the sleep key. */
	if (rc < 0 && reset_panel() == 0) {
		if (operate(0x02) == 0 || reset_panel() == 0) {
			(void)deep_sleep();
		}
	}
	return rc;
}
