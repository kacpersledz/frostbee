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
static int dc, reset, spi;
static struct pin { int port, pin; } busy;
static int64_t now;
static int pulse, stuck, fail, n;
static uint8_t commands[32], planes[2][37440], window[7];
static size_t used[2];

static int64_t k_uptime_get(void) { return now; }
static void k_msleep(int ms) { now += ms; }
#define ARG_UNUSED(x) (void)(x)
#define BIT(x) (1U << (x))
#define K_SEM_DEFINE(name, init, limit) int name = init
#define K_MSEC(x) (x)
#define GPIO_INT_DISABLE 0
#define GPIO_INT_EDGE_BOTH 1
#define GPIO_DISCONNECTED 0
struct device;
typedef unsigned gpio_port_pins_t;
struct gpio_callback {
	void (*handler)(const struct device *, struct gpio_callback *, gpio_port_pins_t);
};
static struct gpio_callback *registered;
static bool armed, released, short_pulse, fail_arm, never_release;
#define gpio_init_callback(cb, fn, mask) ((cb)->handler = (fn))

static int gpio_add_callback(int port, struct gpio_callback *cb)
{
	(void)port;
	assert(!registered);
	registered = cb;
	released = false;
	return 0;
}

static int gpio_remove_callback(int port, struct gpio_callback *cb)
{
	(void)port;
	assert(registered == cb && !armed);
	registered = NULL;
	return 0;
}

static int gpio_pin_interrupt_configure_dt(struct pin *pin, int mode)
{
	assert(pin == &busy && registered);
	if (mode && fail_arm) {
		return -EBUSY;
	}
	armed = mode;
	return 0;
}

static int gpio_pin_configure(int port, int pin, int flags)
{
	assert(port == busy.port && pin == busy.pin && flags == GPIO_DISCONNECTED);
	assert(!armed && !registered);
	released = true;
	return 0;
}

static void transition(void)
{
	assert(armed && registered);
	registered->handler(NULL, registered, BIT(busy.pin));
}

static int gpio_pin_get_dt(struct pin *pin)
{
	assert(pin == &busy);
	return stuck ? stuck > 0 : pulse;
}

static void k_sem_reset(int *sem) { *sem = 0; }
static void k_sem_give(int *sem) { *sem = 1; }
static int k_sem_take(int *sem, int64_t timeout)
{
	if (!*sem && pulse && !never_release) {
		now += 10;
		pulse = 0;
		transition();
	}
	if (!*sem) {
		now += timeout;
		return -EAGAIN;
	}
	*sem = 0;
	return 0;
}

static int gpio_pin_set_dt(int *pin, int value)
{
	*pin = value;
	if (pin == &reset && value) {
		pulse = 0;
	}
	return 0;
}

static unsigned transfers;
static int spi_write_dt(int *bus, struct spi_buf_set *tx)
{
	transfers++;
	struct spi_buf b = *tx->buffers;

	assert(bus == &spi && !reset && tx->count == 1);
	if (!dc) {
		assert(b.len == 1 && n < 32);
		int op = commands[n++] = b.buf[0];
		if (op == fail) {
			return -EIO;
		}
		if (op == 4 || op == 0x12 || op == 2) {
			if (!stuck) {
				/* One coalesced interrupt, possibly already high at ISR entry. */
				pulse = !short_pulse;
				transition();
			}
		}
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
	} else if (op == 0x90) {
		assert(b.len == 7 && b.buf[6] == 1);
		assert(b.buf[0] % 8 == 0 && b.buf[1] % 8 == 7 && b.buf[1] < PANEL_HEIGHT);
		assert(b.buf[1] - b.buf[0] >= 15);
		memcpy(window, b.buf, sizeof(window));
		assert((b.buf[2] * 256 + b.buf[3]) < (b.buf[4] * 256 + b.buf[5]));
		assert(b.buf[4] * 256 + b.buf[5] < PANEL_WIDTH);
	} else if (op == 0xe0 || op == 0xe5) {
		assert(b.len == 1 && *b.buf == (op == 0xe0 ? 2 : 0x6e));
	} else if (op == 0x50 && *b.buf == 0xd7) {
		assert(b.len == 1);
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
	int rc = panel_refresh(render_strip, screen, NULL, NULL, PANEL_WIDTH);
	assert(!armed && !registered && released && !dc && !reset);
	return rc;
}

/* Compile the actual pre-association producer against failing ADC reads. */
#define k_mutex_lock(m, t) assert(!locked++)
#define k_mutex_unlock(m) assert(locked-- == 1)
static int locked, battery_error, submissions, sensor_error, commits;
static int16_t temperature = 2100;
static struct weather queued;
struct measurement_snapshot {
	int16_t temperature, pressure, pressure_tenths;
	uint16_t humidity;
	uint8_t battery_voltage, battery_percentage;
};
static int read_sensor_once(struct measurement_snapshot *s)
{
	assert(locked);
	s->temperature = temperature;
	s->humidity = 5000;
	s->pressure = 1000;
	return sensor_error;
}
static int commit_sensor_values(const struct measurement_snapshot *s)
{
	assert(locked && !sensor_error && s->temperature == temperature);
	commits++;
	return 0;
}
static int reads, report_error, reports;
static bool factory_reset_active;
#include "intervals.h"
typedef int zb_ret_t;
static int delay_ms, alarm_error, retries;
#define RET_OK 0
#define ZB_MILLISECONDS_TO_BEACON_INTERVAL_CEIL(ms) (ms)
#define ZB_SCHEDULE_APP_ALARM(fn, arg, delay) (delay_ms = (delay), alarm_error)
#define dashboard_sample_due(ms) assert((ms) == delay_ms)
#define k_work_reschedule(work, delay) retries++
static int commit_battery_values(uint8_t voltage, uint8_t percentage)
{
	assert(voltage == 32 && percentage == 150);
	reports++;
	return report_error;
}
static int read_battery_once(uint8_t *voltage, uint8_t *charge)
{
	assert(locked);
	reads++;
	*voltage = 32;
	*charge = battery_error ? 0 : 150;
	return battery_error;
}
void display_submit(struct weather values)
{
	assert(!locked);
	queued = values;
	submissions++;
}
static bool zigbee_network_ready = true, recovery_active, ota_in_progress;
#define atomic_get(p) (*(p))
#define FROSTBEE_DISPLAY
#define LOG_ERR(...) ((void)0)
void dashboard_startup(struct weather *w) { display_submit(*w); }
#include "startup.h"
static void display_latest(void) { display_submit(latest); }

static void test_battery_failure(void)
{
	battery_error = -EIO;
	display_startup();
	assert(submissions == 1 && queued.environment == ENV_VALID && queued.temperature == 2100);
	assert(queued.battery == BATTERY_UNAVAILABLE);
	battery_error = 0;
	pack.due = 0;
	display_startup();
	assert(queued.battery == 150);
	/* A first join consumes the startup pair even if the BME280 fails. */
	sensor_error = -EIO;
	assert(sensor_report() == -EIO);
	assert(reads == 2 && reports == 1 && !pack.pending);
	reports = sensor_error = 0;
	remember_battery(32, 150);
	battery_error = -EIO;
	now = pack.due;
	temperature = 2102;
	display_startup();
	assert(queued.temperature == 2102 && queued.battery == 150);
	assert(reads == 3 && pack.pending);
	int64_t due = pack.due;
	assert(due - now == 64800000 && !schedule_sensor() && delay_ms == 600000);
	now = due - 30000;
	alarm_error = -1;
	assert(schedule_sensor() && retries == 1 && pack.due == due);
	alarm_error = 0;
	now += 1000;
	assert(!schedule_sensor() && delay_ms == 29000 && pack.due == due);
	remember_battery(32, 150);
	assert(pack.due == due);
	recovery_active = true;
	battery_error = 0;
	sensor_error = -EIO;
	sensor_report();
	assert(reads == 3 && !reports);
	now = due;
	sensor_report();
	assert(reads == 4 && !reports && pack.pending);
	recovery_active = false;
	ota_in_progress = true;
	now = pack.due;
	sensor_report();
	assert(reads == 5 && !reports);
	ota_in_progress = false;
	report_error = -EIO;
	flush_battery();
	assert(pack.pending && reports == 1);
	report_error = 0;
	flush_battery();
	assert(!pack.pending && reports == 2 && reads == 5);
}

static void expect_update(struct display_state *state, bool refresh)
{
	n = used[0] = used[1] = 0;
	assert(display_update(state, queued) == 0);
	assert(n == (refresh ? (state->partial_count ? 16 : 9) : 0));
}

static void test_environment(void)
{
	struct display_state state = {0};

	latest = (struct weather){.battery = BATTERY_UNAVAILABLE};
	sensor_error = -EIO;
	battery_error = 0;
	pack.due = 0;
	submissions = 0;
	fail = -1;
	display_startup();
	assert(submissions == 1 && queued.environment == ENV_UNAVAILABLE);
	assert(queued.battery == 150);
	expect_update(&state, true);
	assert(!strcmp(state.visible.temperature, "--") && !state.visible.stale);

	weather_battery(&latest, 120);
	display_latest();
	expect_update(&state, true);
	assert(state.visible.charge_width == 14);
	assert(sensor_report() == -EIO);
	display_latest();
	expect_update(&state, false);

	sensor_error = 0;
	assert(sensor_report() == 0);
	display_latest();
	assert(queued.environment == ENV_VALID);
	expect_update(&state, true);
	struct screen good = state.visible;

	sensor_error = -EIO;
	temperature = -4000;
	for (int i = 0; i < 2; ++i) {
		assert(sensor_report() == -EIO);
		display_latest();
		assert(queued.environment == ENV_STALE);
		expect_update(&state, i == 0);
		assert(state.visible.stale);
		assert(!strcmp(state.visible.temperature, good.temperature));
		assert(!strcmp(state.visible.humidity, good.humidity));
		assert(!strcmp(state.visible.pressure, good.pressure));
	}
	sensor_error = 0;
	temperature = 2102;
	assert(sensor_report() == 0);
	display_latest();
	expect_update(&state, true);
	assert(!memcmp(&state.visible, &good, sizeof(good)));
	recovery_active = true;
	assert(sensor_report() == 0);
	recovery_active = false;
	assert(commits == 2);
}

#include "dashboard_preview.h"

static void test_clock_refresh(void)
{
	struct weather w = {.date = {1, 28, 10}, .minute = 8 * 60 + 35, .limit = 2};
	struct display_state state = {0};
	n = used[0] = used[1] = 0;
	fail = -1;
	assert(!display_update(&state, w) && n == 9 && !state.visible.clock[0]);
	n = used[0] = used[1] = 0;
	w.minute++;
	assert(!display_update(&state, w) && !n);
	w.clock_enabled = true;
	assert(!display_update(&state, w) && n == 16 && state.partial_count == 1);
	assert(!strcmp(state.visible.clock, "08:36"));
	n = used[0] = used[1] = 0;
	transfers = 0;
	w.minute++;
	w.header_only = true;
	w.battery = 180;
	assert(!display_update(&state, w) && n == 16 && state.partial_count == 2);
	assert(!state.visible.charge_width);
	unsigned first = window[2] * 256 + window[3];
	unsigned end = window[4] * 256 + window[5] + 1;
	unsigned banks = (window[1] + 1 - window[0]) / 8;
	assert(end - first == 12 && banks == 3 && transfers == 51);
	assert(first > 40 && end <= 80 && end - first <= 16 && window[0] >= 216);
	assert(used[1] == PANEL_WIDTH * COLUMN_BYTES + (end - first) * banks);
	uint8_t strip[16 * COLUMN_BYTES];
	render_strip(&state.visible, first, end - first, strip);
	for (unsigned x = 0; x < end - first; x++)
		assert(!memcmp(planes[1] + PANEL_WIDTH * COLUMN_BYTES + x * banks,
			       strip + x * COLUMN_BYTES + window[0] / 8, banks));
	n = used[0] = used[1] = 0;
	w.minute++;
	assert(!display_update(&state, w) && n == 9 && !state.partial_count);
	n = used[0] = used[1] = 0;
	w.ota = true;
	assert(!display_update(&state, w) && state.visible.ota);
	n = used[0] = used[1] = 0;
	w.ota = false;
	w.header_only = true;
	w.minute += 5;
	assert(!display_update(&state, w) && !state.visible.ota);
	assert(!strcmp(state.visible.clock, "08:43"));
	n = used[0] = used[1] = 0;
	w.limit = 0;
	w.date.day++;
	assert(!display_update(&state, w) && n == 16);
	assert(window[4] * 256 + window[5] > 88);
	n = used[0] = used[1] = 0;
	w.clock_enabled = false;
	assert(!display_update(&state, w) && !state.visible.clock[0]);
}

int main(int argc, char **argv)
{
	test_battery_failure();
	test_environment();
	test_dashboard(argc > 1 ? argv[1] : NULL);
	test_clock_refresh();
	struct screen s;
	format_screen(&s, (struct weather){-5, 9999, 1013, 151, ENV_VALID, false});
	assert(!strcmp(s.temperature, "-0.1"));
	assert(!strcmp(s.humidity, "100"));
	assert(!strcmp(s.pressure, "1013"));
	assert(s.charge_width == 18);
	transfers = 0;
	assert(run(&s, 0, -1) == 0 && transfers == 39);
	assert(n == 9 && !memcmp(commands, "\x00\x61\x50\x10\x13\x04\x12\x02\x07", 9));
	assert(used[0] == 12480 && used[1] == 12480);
	assert(!memcmp(planes[0], planes[1], 12480));
	/* Top separator at x=4, y=24..25, bottom pixel first. */
	assert(planes[0][4 * 30 + 26] == 0xfc);
	assert(planes[0][3 * 30 + 26] == 0xff);
	assert(run(&s, 1, -1) == -ETIMEDOUT && !n && now < 5100);
	assert(run(&s, -1, -1) == -ETIMEDOUT && now < 10100);
	assert(run(&s, 0, 0x12) == -EIO);
	assert(commands[n - 2] == 2 && commands[n - 1] == 7);
	assert(run(&s, 0, -1) == 0);
	short_pulse = true;
	assert(run(&s, 0, -1) == 0 && now == 5);
	assert(run(&s, -1, -1) == -ETIMEDOUT);
	short_pulse = false;
	never_release = true;
	assert(run(&s, 0, -1) == -ETIMEDOUT && now < 10100);
	never_release = false;
	fail_arm = true;
	assert(run(&s, 0, -1) == -EBUSY && !n);
	fail_arm = false;
	assert(run(&s, 0, 2) == -EIO && commands[n - 1] == 7);

	struct weather w = {2100, 5000, 1000, BATTERY_UNAVAILABLE, ENV_VALID, false};
	format_screen(&s, w);
	assert(s.charge_width == BATTERY_UNAVAILABLE);
	assert(!strcmp(s.temperature, "21.0"));
	weather_battery(&w, 0);
	format_screen(&s, w);
	assert(s.charge_width == 0);
	weather_battery(&w, 130);
	weather_battery(&w, BATTERY_UNAVAILABLE);
	assert(w.battery == 130);
	weather_battery(&w, 120);
	assert(w.battery == 120);

	struct display_state state = {0};
	n = used[0] = used[1] = 0;
	fail = -1;
	assert(!display_update(&state, w) && n == 9);
	n = used[0] = used[1] = 0;
	assert(!display_update(&state, w) && !n);
	w.temperature += 4;
	w.humidity += 1;
	w.battery--;
	assert(!display_update(&state, w) && !n);
	w.temperature++;
	fail = 0x12;
	assert(display_update(&state, w) == -EIO && n && !state.valid);
	fail = -1;
	n = used[0] = used[1] = 0;
	assert(!display_update(&state, w) && n == 9);
	n = used[0] = used[1] = 0;
	transfers = 0;
	w.pressure++;
	w.limit = 1;
	assert(!display_update(&state, w) && n == 16);
	assert(transfers == 51 && used[1] == 12480 + 33);
	n = used[0] = used[1] = 0;
	w.battery = 0;
	assert(!display_update(&state, w) && n == 9);
	n = used[0] = used[1] = 0;
	w.inverted = true;
	assert(!display_update(&state, w) && n == 9);
	state = (struct display_state){0};
	n = used[0] = used[1] = 0;
	assert(!display_update(&state, w) && n == 9);
	struct screen before_ota = state.visible;
	w.ota = true;
	w.inverted = false;
	w.temperature = 2200;
	n = used[0] = used[1] = 0;
	assert(!display_update(&state, w) && n == 16);
	assert(state.visible.ota && state.visible.inverted);
	assert(!strcmp(state.visible.temperature, before_ota.temperature));
	n = used[0] = used[1] = 0;
	assert(!display_update(&state, w) && !n);
	w.ota = false;
	w.header_only = true;
	assert(!display_update(&state, w) && n == 9);
	assert(!memcmp(&state.visible, &before_ota, sizeof(before_ota)));
	w.header_only = false;
	n = used[0] = used[1] = 0;
	assert(!display_update(&state, w) && n == 9 && !state.visible.inverted);
	n = used[0] = used[1] = 0;
	w.temperature++;
	transfers = 0;
	w.pressure++;
	fail = 0x91;
	assert(!display_update(&state, w) && state.valid && !state.partial_count);
}
