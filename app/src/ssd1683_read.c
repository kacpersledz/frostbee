// SPDX-License-Identifier: MIT
#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/logging/log.h>
#include <hal/nrf_gpio.h>
LOG_MODULE_REGISTER(ssd1683_read, LOG_LEVEL_INF);

// WD_2 weather.dtsi, physical levels throughout.
enum { SDA = 6, SCK = 8, CS = 11, DC = 36, RESET_PIN = 38, BUSY_PIN = 2 };

static void line(unsigned pin, bool high)
{
	nrf_gpio_pin_write(pin, high);
	k_busy_wait(5);
}

static void drive(bool output)
{
	if (output)
		nrf_gpio_cfg(SDA, NRF_GPIO_PIN_DIR_OUTPUT, NRF_GPIO_PIN_INPUT_CONNECT,
			     NRF_GPIO_PIN_NOPULL, NRF_GPIO_PIN_S0S1, NRF_GPIO_PIN_NOSENSE);
	else
		nrf_gpio_cfg_input(SDA, NRF_GPIO_PIN_NOPULL);
	k_busy_wait(5);
}

static bool sample(void) { return nrf_gpio_pin_read(SDA); }
static bool busy(void) { return nrf_gpio_pin_read(BUSY_PIN); }

static bool reset_ready(void)
{
	LOG_INF("RESET H/L/H 10ms each, BUSY active high");
	k_msleep(10);
	line(RESET_PIN, false);
	k_msleep(10);
	line(RESET_PIN, true);
	k_msleep(10);
	for (int i = 0; i < 3000 && busy(); ++i)
		k_msleep(1);
	return !busy();
}

struct query;
static void report(const struct query *, const uint8_t *, bool, bool, bool);
#include "ssd1683_read.h"

static void report(const struct query *q, const uint8_t *p, bool first, bool same, bool blank)
{
	LOG_INF("%02X %s SSD1683 Rev1 p%u expect=%u %s %s", q->op, q->purpose,
		q->page, q->len, first ? "baseline" : same ? "match" : "MISMATCH",
		blank ? "00/FF inconclusive" : "verify trace");
	LOG_HEXDUMP_INF(p, q->len, "DC0 SDA out CS0 -> SDA input DC1 before SCK fall -> CS1");
	if (q->op == 0x2f)
		LOG_INF("ID=%u BUSY=%u HV/VCI invalid after reset, require POR 01",
			p[0] & 3, (p[0] >> 2) & 1);
	if (q->op == 0x2d && !first && same && !blank)
		LOG_INF("Rev1 hypothesis ONLY p33 spare=%u VCOM=%02X BW mask WS23..0=%02X%02X%02X pingpong=%u version H=%02X I-K unread",
			p[0] >> 7, p[1], p[4], p[3], p[2], (p[6] >> 6) & 1, p[7]);
	k_msleep(100);
}

static void output_pin(unsigned pin, bool high)
{
	line(pin, high);
	nrf_gpio_cfg_output(pin);
}

int main(void)
{
	const struct device *cdc = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
	uint32_t dtr = 0;

	drive(false);
	output_pin(CS, true);
	output_pin(SCK, false);
	output_pin(DC, true);
	output_pin(RESET_PIN, true);
	nrf_gpio_cfg_input(BUSY_PIN, NRF_GPIO_PIN_PULLDOWN);
	while (!device_is_ready(cdc) || uart_line_ctrl_get(cdc, UART_LINE_CTRL_DTR, &dtr) || !dtr)
		k_msleep(100);
	k_sleep(K_SECONDS(5));
	LOG_INF("SSD1683 DIAGNOSTIC WD_2 DEV DTR=1 SPI off GPIO Fig6-2 >=5us per edge");
	uint32_t start = k_uptime_get_32();
	if (investigate()) {
		LOG_INF("10=03 SDA output DC0/1 then CS high SDA input, sleep requested");
		k_msleep(100);
	} else {
		line(RESET_PIN, false);
		LOG_ERR("ABORT BUSY/drive mismatch/unsupported or unstable read, discard metadata, reset held");
	}
	LOG_INF("DONE %u ms CS=1 SCK=0 SDA=input", k_uptime_get_32() - start);
	return 0;
}
