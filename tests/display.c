// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include "weather_render.h"

#define BUILD_ASSERT(x) _Static_assert(x, #x)
#define GPIO_INPUT 0
#define GPIO_OUTPUT_INACTIVE 1
#define spi_is_ready_dt(p) true
#define gpio_is_ready_dt(p) true
#define gpio_pin_configure_dt(p, flags) 0
struct spi_buf { uint8_t *buf; size_t len; };
struct spi_buf_set { struct spi_buf *buffers; int count; };
static int dc, reset, busy, spi;
static int64_t now;
static int pulse, stuck, fail, n;
static uint8_t commands[32], planes[2][12480];
static size_t used[2];

static int64_t k_uptime_get(void) { return now; }
static void k_msleep(int ms) { now += ms; }
static int gpio_pin_get_dt(int *pin)
{
	assert(pin == &busy);
	if (stuck) {
		return stuck > 0;
	}
	int active = pulse;
	pulse = 0;
	return active;
}

static int gpio_pin_set_dt(int *pin, int value)
{
	*pin = value;
	if (pin == &reset && value) {
		pulse = 0;
	}
	return 0;
}

static int spi_write_dt(int *bus, struct spi_buf_set *tx)
{
	struct spi_buf b = *tx->buffers;

	assert(bus == &spi && !reset && tx->count == 1);
	if (!dc) {
		assert(b.len == 1 && n < 32);
		int op = commands[n++] = b.buf[0];
		if (op == fail) {
			return -EIO;
		}
		pulse = op == 4 || op == 0x12 || op == 2;
		return 0;
	}
	int op = commands[n - 1];
	if (op == 0x10 || op == 0x13) {
		int i = op == 0x13;
		assert(used[i] + b.len <= sizeof(planes[i]));
		memcpy(planes[i] + used[i], b.buf, b.len);
		used[i] += b.len;
	} else if (op == 0) {
		assert(b.len == 2 && !memcmp(b.buf, "\x1f\x0d", 2));
	} else if (op == 0x61) {
		assert(b.len == 3 && !memcmp(b.buf, "\xf0\x01\xa0", 3));
	} else {
		assert(b.len == 1 && (op == 0x50 || op == 7));
		assert(*b.buf == (op == 7 ? 0xa5 : 0x97));
	}
	return 0;
}

#include "controller.h"

static int run(struct screen *screen, int fault, int bad_opcode)
{
	now = n = used[0] = used[1] = 0;
	stuck = fault;
	fail = bad_opcode;
	return panel_refresh(render_strip, screen);
}

int main(void)
{
	struct screen s;
	format_screen(&s, (struct weather){-5, 9999, 1013, 151});
	assert(!strcmp(s.lines[0], "  -0.1 *C"));
	assert(!strcmp(s.lines[1], " 100.0 % RH"));
	assert(!strcmp(s.lines[2], "1013 hPa"));
	assert(!strcmp(s.lines[3], "  76 % BAT"));
	assert(run(&s, 0, -1) == 0);
	assert(n == 9 && !memcmp(commands, "\x00\x61\x50\x10\x13\x04\x12\x02\x07", 9));
	assert(used[0] == 12480 && used[1] == 12480);
	assert(!memcmp(planes[0], planes[1], 12480));
	/* Minus sign starts at x=82, y=27 (source 212). */
	assert(planes[0][82 * 30 + 26] == 0x07);
	assert(planes[0][81 * 30 + 26] == 0xff);
	assert(run(&s, 1, -1) == -ETIMEDOUT && !n && now < 5100);
	assert(run(&s, -1, -1) == -ETIMEDOUT && now < 10100);
	assert(run(&s, 0, 0x12) == -EIO);
	assert(commands[n - 2] == 2 && commands[n - 1] == 7);
	assert(run(&s, 0, -1) == 0);
}
