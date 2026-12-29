// SPDX-License-Identifier: MIT
#pragma once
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
	int64_t deadline = k_uptime_get() + BUSY_TIMEOUT_MS;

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
	 * count even if the whole BUSY pulse ends before command() returns. */
	TRY(wait_ready(false));
	k_sem_reset(&edge);
	TRY(command(opcode));
	return wait_ready(true);
}

static int refresh(panel_source render, const void *context, const void *previous,
		   panel_source header, unsigned scan_width);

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
	 * Drop the DT pull too. Leave CS and RESET high, D/C low. */
	int release = gpio_pin_configure(busy.port, busy.pin, GPIO_DISCONNECTED);
	int idle = gpio_pin_set_dt(&dc, 0);

	if (rc) {
		return rc;
	}
	return release ? release : idle;
}
