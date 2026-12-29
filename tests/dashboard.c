// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "weather_display.h"

static struct retained store;
static struct retained *saved = &store;
static struct weather visible;
static unsigned draws, requests[5], alarm;
static uint8_t packet[64], sequence, payload[45];
static unsigned length, freed;
static bool fail_send, no_buffer;
static int64_t seconds;
static unsigned millis, minute_delay, minute_token;

typedef uint8_t zb_uint8_t, zb_bufid_t;
typedef struct { uint16_t addr_short; } zb_addr_u;
typedef struct {
	struct {
		struct {
			struct { struct { uint16_t short_addr; } u; } source;
			uint8_t src_endpoint;
		} common_data;
	} addr_data;
	uint16_t cluster_id, manuf_specific;
	uint8_t cmd_direction, is_common_command, is_manuf_specific, cmd_id, seq_number;
} zb_zcl_parsed_hdr_t;
static zb_zcl_parsed_hdr_t header;

#define BIT(i) (1U << (i))
#define ARG_UNUSED(x) (void)(x)
#define RESET_SOFTWARE 1
#define RESET_POR 2
#define hwinfo_get_reset_cause(p) (*(p) = RESET_SOFTWARE)
#define hwinfo_clear_reset_cause() ((void)0)
#define k_uptime_get() (seconds * 1000 + millis)
static bool joined = true;
#define ZB_JOINED() joined
#define ZB_BUF_INVALID 0
#define zb_buf_get_out() (no_buffer ? ZB_BUF_INVALID : 1)
#define zb_buf_free(b) ((void)(b), freed++)
#define zb_buf_begin(b) payload
#define zb_buf_len(b) length
#define ZB_BUF_GET_PARAM(b, t) (&header)
#define ZB_ZCL_GET_SEQ_NUM() (sequence++)
#define ZB_ZCL_START_PACKET(b) packet
#define ZB_ZCL_FRAME_DIRECTION_TO_CLI 1
#define ZB_AF_SET_ENDPOINT_HANDLER(ep, fn) ((void)(fn))
#define ZB_MILLISECONDS_TO_BEACON_INTERVAL(ms) (ms)
#define ZB_SCHEDULE_APP_ALARM(fn, arg, ms) \
	((fn) != minute_tick ? ((void)(arg), alarm = (ms), 0) : (minute_token = (arg), minute_delay = (ms), 0))
#define ZB_SCHEDULE_APP_ALARM_CANCEL(fn, arg) ((fn) != minute_tick ? (alarm = 0) : (minute_delay = 0))
#define ZB_TRUE 1
#define ZB_FALSE 0
#define RET_OK 0
#define ZB_APS_ADDR_MODE_16_ENDP_PRESENT 2
#define ZB_AF_HA_PROFILE_ID 0x104
#define zb_zcl_finish_and_send_packet(b, p, dest, mode, ep, src, prof, cluster, cb) \
	((void)(dest), (void)(cb), send((p) - packet, cluster))

static int send(size_t len, unsigned cluster)
{
	if (cluster == 0x000a) {
		assert(len == 13 && packet[0] == 0x10 && packet[2] == 0);
		requests[0]++;
	} else {
		assert(cluster == 0xfc71 && packet[0] == 0x15 && packet[1] == 0xf1 && packet[2] == 0xff);
		assert((packet[4] == 2 && len == 6 && packet[5] == 1) || (packet[4] == 4 && len == 8 && packet[5] == 1 && packet[6] == 1 && packet[7] == 1));
		requests[packet[4]]++;
	}
	return fail_send ? -1 : 0;
}

#ifdef TEST_PANEL_TICK
extern void check_scheduled_draw(struct weather w);
static bool drive_panel;
#endif

void display_submit(struct weather w)
{
#ifdef TEST_PANEL_TICK
	if (drive_panel)
		check_scheduled_draw(w);
#endif
	visible = w;
	draws++;
}

#include "cycle.h"

static void reply_seq(enum request id, unsigned size, uint8_t seq)
{
	header = (zb_zcl_parsed_hdr_t){
		.cluster_id = id == CLOCK ? 10 : 0xfc71,
		.manuf_specific = 0xfff1, .cmd_direction = 1,
		.is_common_command = id == CLOCK, .is_manuf_specific = id != CLOCK,
		.cmd_id = id == CLOCK ? 1 : id == OUTSIDE ? 5 : 3,
		.seq_number = seq,
	};
	header.addr_data.common_data.src_endpoint = 1;
	length = size;
	assert(response(1));
}

static void reply(enum request id, unsigned size)
{
	reply_seq(id, size, cycle.sequence[id] + 2 * cycle.retry);
}

static void clock_reply(uint32_t now)
{
	const uint8_t attrs[] = {0, 2, 3, 4, 5};
	const uint8_t types[] = {0xe2, 0x2b, 0x23, 0x23, 0x2b};
	const uint32_t values[] = {now, 0, 0, 0, 0};
	memset(payload, 0, sizeof(payload));
	for (unsigned i = 0; i < 5; i++) {
		payload[8 * i] = attrs[i];
		payload[8 * i + 3] = types[i];
		memcpy(payload + 8 * i + 4, &values[i], 4);
	}
	reply(CLOCK, 40);
}

static void outside_reply(unsigned source)
{
	const uint8_t data[] = {3, 0x34, 0x12, 0x10, 0x27, 0x68, 1, 0x28, 5, 10, 0,
				source, 0, 0, 0, 0, 0, 0, 0, 1};
	memcpy(payload, data, sizeof(data));
	reply(OUTSIDE, sizeof(data));
}

/* 25 bytes adds clock visibility to the 24-byte dark+entity format.
 * A zero flags byte makes the configured sensor report no usable values. */
static void dashboard_reply(size_t size, uint8_t flags, uint64_t source, int dark, uint32_t entity)
{
	memset(payload, 0, sizeof(payload));
	payload[0] = flags;
	payload[1] = 0x34;
	payload[2] = 0x12;
	payload[3] = 0x10;
	payload[4] = 0x27;
	payload[5] = 0x68;
	payload[6] = 1;
	payload[7] = 0x28;
	payload[8] = 5;
	payload[9] = 10;
	memcpy(payload + 11, &source, 8);
	if (size >= 20)
		payload[19] = dark;
	if (size >= 23) {
		size_t off = size >= 24 ? 20 : 19;
		payload[off] = entity;
		payload[off + 1] = entity >> 8;
		payload[off + 2] = entity >> 16;
		payload[off + 3] = entity >> 24;
	}
	if (size == 25)
		payload[24] = 1;
	reply(OUTSIDE, size);
}

static void forecast_payload(void)
{
	const uint8_t data[] = {0x10, 0x0e, 60, 0, 1, 20, 0, 0, 0};
	memcpy(payload, data, sizeof(data));
	for (unsigned i = 9; i < 37; i += 7)
		memcpy(payload + i, "\xff\xff\0\0\x80\xff\xff", 7);
}

static void forecast_reply(void)
{
	forecast_payload();
	reply(FORECAST, 37);
}

static void test_buffers(void)
{
	unsigned before = freed;
	no_buffer = true;
	send_request(CLOCK);
	assert(freed == before);
	no_buffer = false;
	fail_send = true;
	send_request(CLOCK);
	assert(freed == before + 1);
	fail_send = false;
	send_request(CLOCK);
	assert(freed == before + 1);
	sent(1);
	sent(ZB_BUF_INVALID);
	assert(freed == before + 2);
	requests[0] = 0;
}

static void test_history(void)
{
	measurements_t h = {0};
	measurement_t local = {2000, 10010, 5000};
	outside_t out = {1500, 4000, 3};
	history_record(&h, 1799, &local, out);
	history_record(&h, 1800, &local, out);
	history_record(&h, 2100, NULL, (outside_t){0});
	assert(h.newest == 1 && h.valid[1] == 31);
	history_record(&h, 5400, NULL, out);
	assert(!h.valid[2] && h.valid[3] == 12);
	charts_t charts;
	chart_prepare(&charts, &h);
	assert(charts.metric[IN_TEMP].y[46] == UINT8_MAX);
	assert(charts.metric[OUT_TEMP].y[47] != UINT8_MAX);
	local.pressure_tenths += 15;
	history_record(&h, 86400, &local, out);
	assert(h.pressure_change == 15 && !h.newest);
	history_record(&h, 86400 * 3, &local, out);
	assert(h.pressure_change == INT16_MIN && !h.valid[0]);
	history_record(&h, 3600, &local, out);
	assert(!h.newest && h.last_slot == 3600 && !h.valid[1]);
}

static void test_retention(void)
{
	struct retained r;
	restore(&r, false);
	assert(r.settings.start == 360 && r.settings.end == 1320 && r.settings.limit == 10);
	history_record(&r.history, 3600, NULL, (outside_t){1500, 4000, 3});
	r.forecast.received = 3600;
	r.forecast.expires = 4000;
	r.settings.dark = true;
	seal(&r);
	restore(&r, true);
	assert(r.settings.dark && forecast_valid(&r.forecast, 3999));
	assert(!forecast_valid(&r.forecast, 4000));
	r.history.version++;
	restore(&r, true);
	assert(!r.history.valid[0] && r.settings.dark && r.forecast.expires == 4000);
	r.forecast.row.points[0].condition++;
	restore(&r, true);
	assert(!r.forecast.expires && r.settings.dark);
	r.settings.source = 5;
	r.outside.value.available = 3;
	seal(&r);
	r.outside.value.humidity_outside++;
	restore(&r, true);
	assert(!r.outside.value.available && r.settings.dark);
	r.settings_crc++;
	restore(&r, true);
	assert(!r.settings.dark && r.settings.start == 360);
	restore(&r, false);
	assert(!r.settings.dark);
}

static void test_dashboard_local(void)
{
	struct weather local = {.environment = ENV_VALID, .temperature = 2000,
				.pressure_tenths = 10123, .humidity = 4000};
	unsigned before = draws;
	unsigned sent = requests[2] + requests[4];

	seconds += 1800;
	dashboard_local(&local);
	assert(draws == before + 1);
	assert(requests[2] + requests[4] == sent);
	assert(store.history.last_slot == (int64_t)utc() - utc() % SLOT_SECONDS);
	assert(store.history.valid[store.history.newest] ==
	       ((1 << IN_TEMP) | (1 << IN_RH) | (1 << PRESSURE)));
	dashboard_local(&local);
	assert(draws == before + 2);
	saved->settings.start = 1000;
	saved->settings.end = 1100;
	seconds += SLOT_SECONDS;
	dashboard_local(&local);
	assert(draws == before + 2);
	assert(saved->history.valid[saved->history.newest] == 19);
	dashboard_cycle(&local, true);
	uint8_t token = cycle.alarm_id;
	assert(cycle.pending);
	dashboard_ota(true);
	assert(!cycle.pending && visible.ota && draws == before + 3);
	dashboard_ota(true);
	dashboard_cycle(&local, false);
	seconds += SLOT_SECONDS;
	dashboard_local(&local);
	assert(draws == before + 3 && saved->history.valid[saved->history.newest] == 19);
	dashboard_ota(false);
	assert(!visible.ota && draws == before + 4);
	dashboard_cycle(&local, true);
	timeout(token);
	assert(!cycle.retry && cycle.pending == BIT(CLOCK));
	dashboard_cancel();
}

/* Wire formats: 19 legacy, 20 dark, 23 entity, 24 dark+entity. Source bytes
 * occupy the little-endian u64 at offset 11; the entity follows the dark byte. */
static const uint8_t reply_fresh[] = {
	3, 0x34, 0x12, 0x10, 0x27, 0x68, 0x01, 0x28, 0x05, 0x0a, 0x00,
	5, 0, 0, 0, 0, 0, 0, 0, 1, 9, 0, 0, 0};
static const uint8_t reply_unavailable[] = {
	0, 0, 0, 0, 0, 0x68, 0x01, 0x28, 0x05, 0x0a, 0,
	5, 0, 0, 0, 0, 0, 0, 0, 1, 9, 0, 0, 0};
static const uint8_t reply_partial[] = {
	1, 0x50, 0xc3, 0, 0, 0x68, 0x01, 0x28, 0x05, 0x0a, 0,
	5, 0, 0, 0, 0, 0, 0, 0, 1, 9, 0, 0, 0};
static const uint8_t reply_other_source[] = {
	0, 0, 0, 0, 0, 0x68, 0x01, 0x28, 0x05, 0x0a, 0,
	6, 0, 0, 0, 0, 0, 0, 0, 1, 9, 0, 0, 0};
static const uint8_t reply_legacy[] = {
	3, 0x34, 0x12, 0x10, 0x27, 0x68, 0x01, 0x28, 0x05, 0x0a, 0x00,
	1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t reply_entity_8[] = {
	3, 0x34, 0x12, 0x10, 0x27, 0x68, 0x01, 0x28, 0x05, 0x0a, 0x00,
	5, 0, 0, 0, 0, 0, 0, 0, 1, 8, 0, 0, 0};

static void test_entity_and_stale(void)
{
	struct weather local = {.environment = ENV_VALID, .pressure_tenths = 10123};
	uint8_t fresh;
	unsigned before;

	/* A forecast cached for one source must not survive a source change. */
	saved = &store;
	memset(saved, 0, sizeof(*saved));
	saved->settings = DEFAULT_SETTINGS;
	saved->settings.source = 5;
	saved->history = (measurements_t){.pressure_change = INT16_MIN};
	saved->settings.limit = 42;
	assert(decode_dashboard(saved, reply_fresh, sizeof(reply_fresh), 1000, &fresh));
#ifdef FROSTBEE_SSD1683
	assert(saved->settings.limit == 42); /* Ignore the WD_1 field at bytes 9–10. */
#else
	assert(saved->settings.limit == 10);
#endif
	assert(fresh == 3 && !saved->outside.stale);
	saved->forecast.received = 1000;
	saved->forecast.expires = 4600;
	saved->entity = 9;
	assert(decode_dashboard(saved, reply_fresh, sizeof(reply_fresh), 1000, &fresh));
	assert(saved->entity == 9 && saved->forecast.expires == 4600);
	assert(decode_dashboard(saved, reply_entity_8, sizeof(reply_entity_8), 1000, &fresh));
	assert(!saved->forecast.expires);
	assert(saved->entity == 8);
	/* Expiry must never be renewed by a later dashboard reply. */
	assert(!forecast_valid(&saved->forecast, 1000));

	/* Disabling the forecast source clears the cached forecast. */
	saved->forecast.received = 1000;
	saved->forecast.expires = 4600;
	saved->entity = 9;
	{
		static const uint8_t reply_entity_0[] = {
			3, 0x34, 0x12, 0x10, 0x27, 0x68, 0x01, 0x28, 0x05, 0x0a, 0x00,
			5, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0};
		assert(decode_dashboard(saved, reply_entity_0, sizeof(reply_entity_0), 1000, &fresh));
	}
	assert(saved->entity == 0 && !saved->forecast.expires);

	/* Legacy replies preserve the current theme and source identifier. */
	saved->settings.dark = true;
	saved->entity = 9;
	saved->forecast.expires = 4600;
	saved->forecast.received = 1000;
	assert(decode_dashboard(saved, reply_legacy, sizeof(reply_legacy), 1000, &fresh));
	assert(saved->settings.dark && saved->entity == 9);
	assert(saved->forecast.expires == 4600);
	/* A dark-mode legacy reply can still reset the theme to light. */
	{
		const uint8_t light[] = {3, 0x34, 0x12, 0x10, 0x27, 0x68, 0x01, 0x28, 0x05, 0x0a,
					 0, 1, 0, 0, 0, 0, 0, 0, 0, 0};
		assert(decode_dashboard(saved, light, sizeof(light), 1000, &fresh));
		assert(!saved->settings.dark);
	}

	/* An unavailable configured sensor keeps the last valid snapshot and
	 * flags it stale; only fresh values may reach a history slot. */
	saved->settings.source = 5;
	saved->entity = 9;
	saved->forecast = (struct forecast_cache){0};
	assert(decode_dashboard(saved, reply_fresh, sizeof(reply_fresh), 1000, &fresh));
	assert(fresh == 3 && saved->outside.received == 1000);
	assert(decode_dashboard(saved, reply_unavailable, sizeof(reply_unavailable), 1600, &fresh));
	assert(!fresh && saved->outside.stale);
	assert(saved->outside.value.available == 3);
	assert(saved->outside.value.temperature_outside == 0x1234);
	assert(saved->outside.received == 1000);
	assert(decode_dashboard(saved, reply_partial, sizeof(reply_partial), 2200, &fresh));
	assert(fresh == 1 && saved->outside.stale == OUTSIDE_HUMIDITY);
	assert(saved->outside.received == 2200);
	assert(saved->outside.value.temperature_outside == (int16_t)0xc350);
	assert(saved->humidity_received == 1000 && saved->outside.value.available == 3);
	seal(saved);
	restore(saved, true);
	assert(saved->outside.stale == 2 && saved->humidity_received == 1000);
	expire_data(saved, 87400);
	assert(saved->outside.value.available == 1 && !saved->outside.stale);
	uint8_t rh[sizeof(reply_fresh)];
	memcpy(rh, reply_fresh, sizeof(rh));
	rh[0] = 2;
	assert(decode_dashboard(saved, rh, sizeof(rh), 87500, &fresh));
	assert(fresh == 2 && saved->outside.stale == 1);
	expire_data(saved, 88600);
	assert(saved->outside.value.available == 2 && !saved->outside.stale);
	seal(saved);
	saved->humidity_received++;
	restore(saved, true);
	assert(!saved->outside.value.available);
	assert(decode_dashboard(saved, reply_fresh, sizeof(reply_fresh), 1000, &fresh));
	saved->outside.stale = 1;
	saved->outside_crc = CHECKSUM(saved, outside, 0x57444f01);
	restore(saved, true);
	assert(saved->humidity_received == 1000 && saved->outside.stale == 3);
	assert(saved->outside_crc != CHECKSUM(saved, outside, 0x57444f01));
	rh[0] = 3;
	rh[3] = rh[4] = 0xff;
	assert(decode_dashboard(saved, rh, sizeof(rh), 1600, &fresh));
	assert(fresh == 1 && saved->outside.stale == 2 && saved->humidity_received == 1000);
	assert(saved->outside.value.humidity_outside == 10000);
	/* Changing the configured sensor discards the old snapshot entirely. */
	assert(decode_dashboard(saved, reply_other_source, sizeof(reply_other_source), 2800, &fresh));
	assert(!fresh && !saved->outside.stale);
	assert(!saved->outside.value.available);
	assert(saved->settings.source == 6);
	assert(decode_dashboard(saved, reply_fresh, sizeof(reply_fresh), 3000, &fresh));
	expire_data(saved, 3000 + 86400 - 1);
	assert(saved->outside.value.available == 3);
	expire_data(saved, 3000 + 86400);
	assert(!saved->outside.value.available);

	/* End-to-end: an unavailable reply during a live cycle records a gap. */
	seconds += 1800;
	cycle.forecast_due = utc() + 3600;
	saved->settings = DEFAULT_SETTINGS;
	saved->settings.source = 6;
	saved->entity = 9;
	saved->history = (measurements_t){.pressure_change = INT16_MIN};
	{
		/* Seed a recent valid snapshot so the unavailable reply has
		 * something to preserve; expire_data drops older caches. */
		static const uint8_t seed[] = {3, 0x34, 0x12, 0x10, 0x27, 0x68, 0x01,
			0x28, 0x05, 0x0a, 0x00, 6, 0, 0, 0, 0, 0, 0, 0, 1, 9, 0, 0, 0};
		assert(decode_dashboard(saved, seed, sizeof(seed), utc() - 600, &fresh));
		assert(!saved->outside.stale);
	}
	cycle.sync = false;
	cycle.was_active = true;
	cycle.manual = false;
	cycle.period = active_period(saved->settings, local_seconds(&cycle.clock, uptime()));
	before = draws;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE));
	dashboard_reply(24, 0, 6, 1, 9);
	assert(saved->outside.stale && !cycle.fresh);
	assert(draws == before + 1);
	{
		unsigned i = saved->history.newest;
		assert(!(saved->history.valid[i] & ((1 << OUT_TEMP) | (1 << OUT_RH))));
		assert(saved->history.valid[i] & (1 << IN_TEMP));
	}
	dashboard_cycle(&local, false);
	dashboard_reply(24, 3, 6, 1, 9);
	assert(!saved->outside.stale && cycle.fresh);
	assert(draws == before + 2);
	cycle.forecast_due = utc() + 7200;
	for (int mask = 1; mask <= 2; mask++) {
		seconds += SLOT_SECONDS;
		dashboard_cycle(&local, false);
		dashboard_reply(24, mask, 6, 1, 9);
		unsigned bits = saved->history.valid[saved->history.newest];
		assert(((bits >> OUT_TEMP) & 3) == (unsigned)mask);
		assert(saved->outside.stale == (3 ^ mask));
	}
	dashboard_cycle(&local, false);
	timeout(cycle.alarm_id);
	timeout(cycle.alarm_id);
	assert(saved->outside.stale == 3);
	dashboard_cycle(&local, false);
	dashboard_reply(24, 3, 0, 1, 9);
	assert(!saved->outside.value.available && !saved->outside.stale);
	for (int i = 0; i < SLOTS; i++)
		assert(!(saved->history.valid[i] & ((1 << OUT_TEMP) | (1 << OUT_RH))));
}

static void fire_minute(void)
{
	assert(minute_delay && cycle.minute_armed);
	millis += minute_delay;
	seconds += millis / 1000;
	millis %= 1000;
	minute_delay = 0;
	minute_tick(minute_token);
}

static void test_clock(void)
{
	struct weather local = {.environment = ENV_VALID, .temperature = 2000};
	memset(&cycle, 0, sizeof(cycle));
	cycle.sync = true;
	restore(saved, false);
	seconds = 0;
	millis = 250;
	dashboard_startup(&local);
	assert(!visible.clock_enabled && !minute_delay);
	dashboard_cycle(&local, false);
	timeout(cycle.alarm_id);
	timeout(cycle.alarm_id);
	dashboard_reply(25, 3, 5, 0, 9);
	forecast_reply();
	for (unsigned i = 0; i < 4; i++)
		timeout(cycle.alarm_id);
	assert(visible.clock_enabled && !cycle.clock.valid && !minute_delay);
	restore(saved, true);
	assert(saved->clock_enabled);
	dashboard_cycle(&local, false);
	clock_reply(86400 + 8 * 3600 + 35 * 60 + 17);
	dashboard_reply(25, 3, 5, 0, 9);
	forecast_reply();
	assert(visible.minute == 515 && minute_delay == 42750);
	struct retained before = *saved;
	unsigned sent = requests[0] + requests[2] + requests[4];
	unsigned count = draws;
#ifdef TEST_PANEL_TICK
	check_scheduled_draw(visible);
	drive_panel = true;
#endif
	fire_minute();
#ifdef TEST_PANEL_TICK
	drive_panel = false;
#endif
	assert(visible.minute == 516 && visible.header_only && !visible.force);
	assert(draws == count + 1 && minute_delay == 60000);
	assert(!memcmp(&before, saved, sizeof(before)));
	assert(requests[0] + requests[2] + requests[4] == sent);
	uint8_t old_token = minute_token;
	dashboard_ota(true);
	assert(visible.ota && !minute_delay);
	seconds += 90;
	minute_tick(old_token);
	assert(draws == count + 2);
	dashboard_ota(false);
	assert(!visible.ota && visible.minute == 517 && minute_delay == 30000);
	minute_tick(old_token);
	assert(draws == count + 3);
	dashboard_cycle(&local, false);
	assert(!minute_delay);
	dashboard_reply(24, 3, 5, 0, 9);
	assert(visible.clock_enabled && minute_delay == 30000);
	dashboard_cycle(&local, false);
	payload[24] = 2;
	reply(OUTSIDE, 25);
	assert(visible.clock_enabled && minute_delay == 30000);
	dashboard_cycle(&local, false);
	payload[24] = 0;
	reply(OUTSIDE, 25);
	assert(!visible.clock_enabled && !minute_delay);
	restore(saved, true);
	assert(!saved->clock_enabled);
	dashboard_cycle(&local, false);
	dashboard_sample_due(30000);
	dashboard_reply(25, 3, 5, 0, 9);
	assert(visible.clock_enabled && !minute_delay);
	seconds += 30;
	dashboard_cycle(&local, false);
	dashboard_sample_due(600000);
	dashboard_reply(24, 3, 5, 0, 9);
	assert(visible.minute == 518 && minute_delay == 60000);
	dashboard_cycle(&local, true);
	clock_reply(86400 + 21 * 3600 + 59 * 60 + 30);
	dashboard_reply(25, 3, 5, 0, 9);
	forecast_reply();
	assert(minute_delay == 30000);
	count = draws;
	fire_minute();
	assert(draws == count && minute_delay == 8 * 3600000);
	dashboard_ota(true);
	assert(visible.ota && !minute_delay);
	dashboard_ota(false);
	assert(!visible.ota && minute_delay == 8 * 3600000);
	dashboard_cycle(&local, true);
	clock_reply(86400 + 23 * 3600);
	dashboard_reply(25, 3, 5, 0, 9);
	forecast_reply();
	assert(visible.minute == 23 * 60 && minute_delay == 7 * 3600000);
	fire_minute();
	assert(visible.minute == 360 && minute_delay == 60000);
	dashboard_cancel();
	cycle.clock.start = utc() + 60;
	cycle.clock.end = utc() + 7200;
	cycle.clock.shift = 3600;
	schedule_minute();
	fire_minute();
	assert(visible.minute == 421 && minute_delay == 60000);
	dashboard_cancel();
	saved->clock_crc++;
	restore(saved, true);
	assert(!saved->clock_enabled && saved->settings.source == 5);
}

static void test_startup_forecast(void)
{
	struct weather local = {.environment = ENV_VALID};
	memset(&cycle, 0, sizeof(cycle));
	cycle.sync = true;
	restore(saved, false);
	dashboard_startup(&local);
	dashboard_cycle(&local, false);
	clock_reply(86400 + 8 * 3600 + 5 * 60);
	outside_reply(1);
	for (unsigned i = 0; i < 4; i++)
		timeout(cycle.alarm_id);
	assert(!visible.forecast.points[0].minute);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(cycle.pending == (BIT(OUTSIDE) | BIT(FORECAST)));
	outside_reply(1);
	forecast_reply();
	assert(visible.forecast.points[0].minute == 61);

	/* Legacy replies without a configured entity keep the hourly phase. */
	memset(&cycle, 0, sizeof(cycle));
	cycle.sync = true;
	restore(saved, false);
	dashboard_startup(&local);
	dashboard_cycle(&local, false);
	clock_reply(86400 + 8 * 3600 + 5 * 60);
	outside_reply(1);
	memset(payload, 0, sizeof(payload));
	for (unsigned i = 2; i < 37; i += 7)
		memcpy(payload + i, "\xff\xff\0\0\x80\xff\xff", 7);
	reply(FORECAST, 37);
	assert(!cycle.pending && !visible.forecast.points[0].minute);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE));
	outside_reply(1);
}

static void empty_reply(uint32_t entity)
{
	memset(payload, 0, sizeof(payload));
	for (unsigned i = 2; i < 37; i += 7)
		memcpy(payload + i, "\xff\xff\0\0\x80\xff\xff", 7);
	memcpy(payload + 37, &entity, 4);
	reply(FORECAST, 45);
}

static void test_retries(void)
{
	struct weather local = {.environment = ENV_VALID};
	enum { BOTH_MISSING, OUTSIDE_FIRST, FORECAST_FIRST };
	for (unsigned mode = BOTH_MISSING; mode <= FORECAST_FIRST; mode++) {
		memset(&cycle, 0, sizeof(cycle));
		cycle.sync = true;
		restore(saved, false);
		dashboard_startup(&local);
		dashboard_cycle(&local, false);
		unsigned outside = requests[4], forecast = requests[2];
		sequence = 252;
		clock_reply(86400 + 8 * 3600);
		for (unsigned i = 0; i < 4; i++) {
			assert(alarm == (i ? 4000 : 2000));
			assert(requests[4] == outside + (mode == OUTSIDE_FIRST ? 1 : i + 1));
			assert(requests[2] == forecast + (mode == FORECAST_FIRST ? 1 : i + 1));
			if (!i && mode == OUTSIDE_FIRST)
				dashboard_reply(24, 1, 5, 0, 9);
			else if (mode != OUTSIDE_FIRST && !(i == 3 && mode == FORECAST_FIRST))
				dashboard_reply(24, 0, 5, 0, 9);
			if (!i && mode == FORECAST_FIRST)
				forecast_reply();
			else if (mode != FORECAST_FIRST)
				reply(FORECAST, 3);
			assert(cycle.pending);
			if (i == 3 && mode == FORECAST_FIRST) {
				dashboard_reply(24, 2, 5, 0, 9);
				assert(cycle.fresh == 2 && !saved->outside.received);
			}
			timeout(cycle.alarm_id);
		}
		assert(!cycle.pending && !cycle.startup);
		if (mode == OUTSIDE_FIRST)
			assert(cycle.fresh == 1 && !saved->humidity_received);
	}
}

static void test_startup_replay(void)
{
	struct weather local = {.environment = ENV_VALID};
	memset(&cycle, 0, sizeof(cycle));
	cycle.sync = true;
	restore(saved, false);
	dashboard_startup(&local);
	const unsigned initial = requests[2], outside = requests[4];
	dashboard_cycle(&local, false);
	clock_reply(86400 + 8 * 3600);
	dashboard_reply(24, 0, 5, 0, 9);
	empty_reply(9);
	timeout(cycle.alarm_id);
	forecast_reply();
	assert(cycle.pending == BIT(OUTSIDE) && forecast_valid(&saved->forecast, utc()));
	timeout(cycle.alarm_id);
	assert(requests[2] == initial + 2 && requests[4] == outside + 3);
	dashboard_reply(24, 3, 5, 0, 9);
	assert(!cycle.pending && !alarm);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE) && requests[2] == initial + 2);
	dashboard_reply(24, 3, 5, 0, 9);
}

static void test_empty_forecast(void)
{
	struct weather local = {.environment = ENV_VALID};
	memset(&cycle, 0, sizeof(cycle));
	cycle.sync = true;
	restore(saved, false);
	dashboard_startup(&local);
	const unsigned outside = requests[4], initial = requests[2];
	dashboard_cycle(&local, false);
	clock_reply(86400 + 21 * 3600 + 40 * 60);
	empty_reply(9);
	dashboard_reply(24, 3, 5, 0, 9);
	const unsigned send_ms[] = {0, 2000, 6000, 10000};
	unsigned elapsed = 0;
	for (unsigned i = 0; i < 4; i++) {
		if (i)
			empty_reply(9);
		assert(elapsed == send_ms[i] && requests[2] == initial + i + 1);
		assert(requests[4] == outside + 1);
		assert(cycle.pending == (i == 3 ? 0 : BIT(FORECAST)));
		assert(!saved->forecast.received && !saved->forecast.expires);
		if (!cycle.pending)
			break;
		elapsed += alarm;
		seconds += alarm / 1000;
		timeout(cycle.alarm_id);
	}
	assert(elapsed == 10000 && !alarm && !cycle.pending && !cycle.startup);
	assert(requests[2] == initial + 4);
	seconds += 600 - elapsed / 1000;
	dashboard_cycle(&local, false);
	dashboard_reply(24, 3, 5, 0, 9);
	empty_reply(9);
	assert(!cycle.pending && requests[2] == initial + 5);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(requests[2] == initial + 5);
	dashboard_reply(24, 3, 5, 0, 9);
	seconds += 8 * 3600;
	dashboard_cycle(&local, false);
	clock_reply(2 * 86400 + 6 * 3600);
	assert(requests[2] == initial + 6);
	dashboard_reply(24, 3, 5, 0, 9);
	forecast_reply();
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE) && requests[2] == initial + 6);
	dashboard_reply(24, 3, 5, 0, 9);
	seconds += 3000;
	dashboard_cycle(&local, false);
	assert(requests[2] == initial + 7);
	empty_reply(0);
	dashboard_reply(24, 0, 0, 0, 0);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE) && requests[2] == initial + 7);
	dashboard_reply(24, 0, 0, 0, 0);
}

static void start_exchange(struct weather *local, uint32_t now)
{
	memset(&cycle, 0, sizeof(cycle));
	cycle.sync = true;
	restore(saved, false);
	dashboard_startup(local);
	dashboard_cycle(local, false);
	sequence = 247; /* Outside starts at 247, forecast at 254. */
	clock_reply(now);
}

static void forecast_from(uint32_t entity, uint8_t seq)
{
	forecast_payload();
	uint32_t expires = utc() + 3600;
	memcpy(payload + 37, &entity, 4);
	memcpy(payload + 41, &expires, 4);
	reply_seq(FORECAST, 45, seq);
}

static void test_reconnect(void)
{
	struct weather local = {.environment = ENV_VALID};
	start_exchange(&local, 86400 + 8 * 3600);
	dashboard_reply(24, 3, 5, 0, 9);
	uint8_t old = cycle.sequence[FORECAST];
	unsigned sent = requests[2];
	joined = false;
	timeout(cycle.alarm_id);
	assert(!cycle.pending && !cycle.forecast_due && requests[2] == sent);
	dashboard_local(&local);
	seconds += 600;
	joined = true;
	dashboard_cycle(&local, false);
	assert(requests[2] == sent + 1);
	forecast_from(8, old);
	assert(saved->entity == 9 && !saved->forecast.received);
	dashboard_reply(24, 3, 5, 0, 9);
	forecast_from(9, cycle.sequence[FORECAST]);
	assert(!cycle.pending && visible.forecast.points[0].minute);
}

static void test_last_empty_sensor(void)
{
	struct weather local = {.environment = ENV_VALID};
	start_exchange(&local, 86400 + 8 * 3600);
	forecast_from(9, 254);
	for (int i = 0; i < 3; i++)
		timeout(cycle.alarm_id);
	// A delayed empty response must still leave the final attempt eligible.
	memset(payload, 0, sizeof(payload));
	payload[11] = 5;
	payload[20] = 9;
	reply_seq(OUTSIDE, 24, cycle.sequence[OUTSIDE] + 4);
	assert(cycle.pending == BIT(OUTSIDE) && alarm);
	dashboard_reply(24, 0, 5, 0, 9);
	assert(!cycle.pending && !alarm && visible.forecast.points[0].minute);
}

static void test_hourly_cache_miss(void)
{
	struct weather local = {.environment = ENV_VALID};
	start_exchange(&local, 86400 + 8 * 3600);
	dashboard_reply(24, 3, 5, 0, 9);
	forecast_reply();
	unsigned initial = requests[2];

	seconds += 3600;
	dashboard_cycle(&local, false);
	dashboard_reply(24, 3, 5, 0, 9);
	assert(!cycle.startup && cycle.pending == BIT(FORECAST));
	empty_reply(9);
	assert(!cycle.pending && !alarm && requests[2] == initial + 1);

	seconds += 600;
	dashboard_cycle(&local, false);
	assert(requests[2] == initial + 2);
	dashboard_reply(24, 3, 5, 0, 9);
	forecast_reply();
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE) && requests[2] == initial + 2);
	dashboard_reply(24, 3, 5, 0, 9);
}

static void test_sequences(void)
{
	struct weather local = {.environment = ENV_VALID};
	start_exchange(&local, 86400 + 8 * 3600);
	assert(cycle.sequence[FORECAST] == 254);
	forecast_from(9, 0); /* Future attempt after wrap. */
	forecast_from(9, 255); /* Reserved gap. */
	forecast_from(9, cycle.sequence[OUTSIDE]);
	assert(!saved->entity && cycle.pending == (BIT(OUTSIDE) | BIT(FORECAST)));
	timeout(cycle.alarm_id);
	assert(packet[3] == 0);
	forecast_from(9, 254); /* Delayed first attempt. */
	assert(cycle.pending == BIT(OUTSIDE) && saved->entity == 9);
	dashboard_reply(24, 3, 5, 0, 9);
	forecast_from(8, 0);
	assert(!cycle.pending && saved->entity == 9);

	start_exchange(&local, 86400 + 8 * 3600);
	dashboard_reply(24, 3, 5, 0, 9);
	fail_send = true;
	timeout(cycle.alarm_id);
	fail_send = false;
	forecast_from(9, 0);
	assert(cycle.pending == BIT(FORECAST));
	timeout(cycle.alarm_id);
	forecast_from(9, 2);
	assert(!cycle.pending && saved->forecast.received);

	/* The allocator crosses 255 to 0 between request types. */
	sequence = 249;
	cycle.startup = true;
	request(BIT(OUTSIDE) | BIT(FORECAST));
	assert(cycle.sequence[FORECAST] == 0);
	forecast_from(9, 255);
	assert(cycle.pending & BIT(FORECAST));
	forecast_from(9, 0);
	assert(cycle.pending == BIT(OUTSIDE));
	dashboard_reply(24, 3, 5, 0, 9);
}

static void test_superseded_source(void)
{
	struct weather local = {.environment = ENV_VALID};
	start_exchange(&local, 86400 + 8 * 3600);
	timeout(cycle.alarm_id);
	dashboard_reply(24, 0, 5, 0, 0);
	assert(cycle.pending == BIT(OUTSIDE));
	payload[0] = 3;
	payload[20] = 9;
	reply_seq(OUTSIDE, 24, cycle.sequence[OUTSIDE]);
	assert(!saved->entity && cycle.pending == BIT(OUTSIDE));
	forecast_from(9, 254);
	assert(!saved->forecast.received);
	timeout(cycle.alarm_id);
	dashboard_reply(24, 3, 5, 0, 0);
	assert(!cycle.pending);

	start_exchange(&local, 86400 + 8 * 3600);
	timeout(cycle.alarm_id);
	empty_reply(10);
	forecast_from(9, 254);
	assert(saved->entity == 10 && !saved->forecast.received);
	dashboard_reply(24, 3, 5, 0, 10);
	timeout(cycle.alarm_id);
	forecast_from(10, 2);
	assert(!cycle.pending && saved->forecast.received);
}

static void test_source_change(void)
{
	struct weather local = {.environment = ENV_VALID};
	for (unsigned first = 0; first < 2; first++) {
		start_exchange(&local, 86400 + 8 * 3600);
		forecast_from(9, 254);
		dashboard_reply(24, 3, 5, 0, 9);
		assert(visible.forecast.points[0].minute);
		dashboard_cycle(&local, true);
		clock_reply(utc());
		uint8_t old = cycle.sequence[FORECAST];
		if (first)
			forecast_from(9, old);
		dashboard_reply(24, 3, 5, 0, 0);
		forecast_from(9, old);
		assert(!cycle.pending && !saved->entity && !saved->forecast.expires);
		assert(!visible.forecast.points[0].minute);
		seconds += 600;
		dashboard_cycle(&local, false);
		assert(cycle.pending == BIT(OUTSIDE));
		dashboard_reply(24, 3, 5, 0, 10);
		seconds += 600;
		dashboard_cycle(&local, false);
		assert(cycle.pending & BIT(FORECAST));
		forecast_from(9, old);
		assert(saved->entity == 10 && !saved->forecast.received);
		uint8_t seq = cycle.sequence[FORECAST];
		if (first)
			forecast_from(10, seq);
		dashboard_reply(24, 3, 5, 0, 11);
		forecast_from(10, seq);
		assert(saved->entity == 11 && !saved->forecast.received);
		if (first) {
			seconds += 600;
			dashboard_cycle(&local, false);
			assert(cycle.pending & BIT(FORECAST));
			dashboard_reply(24, 3, 5, 0, 11);
		} else {
			timeout(cycle.alarm_id);
		}
		forecast_from(11, cycle.sequence[FORECAST] + 2 * cycle.retry);
		assert(!cycle.pending && visible.forecast.points[0].minute);
		seconds += 600;
		dashboard_cycle(&local, false);
		assert(cycle.pending == BIT(OUTSIDE));
		dashboard_reply(24, 3, 5, 0, 11);
	}
}

static void test_quiet_startup(void)
{
	struct weather local = {.environment = ENV_VALID};
	unsigned before = requests[2];
	start_exchange(&local, 86400 + 23 * 3600);
	assert(cycle.pending == BIT(OUTSIDE));
	dashboard_reply(24, 3, 5, 0, 9);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(!cycle.pending && requests[2] == before);
	seconds += 7 * 3600 - 600;
	dashboard_cycle(&local, false);
	clock_reply(2 * 86400 + 6 * 3600);
	assert(requests[2] == before + 1);
	dashboard_reply(24, 3, 5, 0, 9);
	empty_reply(9);
	assert(!cycle.pending && !alarm);
}

static void test_forecast_frame(const char *file)
{
	struct weather local = {.environment = ENV_VALID};
	FILE *stream = fopen(file, "rb");
	assert(stream && fread(payload, 1, sizeof(payload), stream) == sizeof(payload));
	fclose(stream);
	uint8_t bytes[sizeof(payload)];
	memcpy(bytes, payload, sizeof(bytes));
	const uint32_t now = 828048600;
	dashboard_cycle(&local, true);
	clock_reply(now);
	memcpy(payload, bytes, sizeof(payload));
	reply(FORECAST, sizeof(payload));
	assert(saved->forecast.expires == now + 1800);
	uint32_t entity = saved->entity;
	dashboard_reply(24, 3, 5, 1, entity);
	assert(visible.forecast.points[0].minute == 1381);
	assert(visible.forecast.points[0].temperature == -32);
	assert(visible.forecast.points[1].minute == 61);
	restore(saved, true);
	assert(forecast_valid(&saved->forecast, now + 1799));
	assert(!forecast_valid(&saved->forecast, now + 1800));
	dashboard_cycle(&local, true);
	clock_reply(now + 600);
	dashboard_reply(24, 3, 5, 1, entity);
	memcpy(payload, bytes, sizeof(payload));
	reply(FORECAST, sizeof(payload));
	assert(saved->forecast.expires == now + 1800);
	saved->entity++;
	restore(saved, true);
	assert(!saved->forecast.expires && saved->settings.dark);
	dashboard_cycle(&local, true);
	clock_reply(now + 600);
	dashboard_reply(24, 3, 5, 1, entity + 1);
	memcpy(payload, bytes, sizeof(payload));
	reply(FORECAST, sizeof(payload));
	assert(!saved->forecast.expires);
	assert(cycle.pending == BIT(FORECAST));
	timeout(cycle.alarm_id);
	timeout(cycle.alarm_id);
	assert(!visible.forecast.points[0].minute);
}

int main(int argc, char **argv)
{
	test_buffers();
	test_history();
	test_retention();
	struct settings overnight = {.start = 1320, .end = 360};
	assert(active_hours(overnight, 0) && active_hours(overnight, 1320));
	assert(!active_hours(overnight, 360));
	assert(active_hours((struct settings){0}, 800));
	date_reference_t dst = {.valid = true, .start = 100, .end = 200, .shift = 3600};
	assert(local_seconds(&dst, 100) - local_seconds(&dst, 99) == 3601);
	assert(local_seconds(&dst, 201) - local_seconds(&dst, 200) == -3599);
	dst.zone = 3600;
	assert(local_seconds(&dst, 100) == 946684800 + 100 + 7200);
	assert(local_seconds(&dst, 201) == 946684800 + 201 + 3600);
	assert(active_period(overnight, 86400 - 60) == active_period(overnight, 86400 + 60));

	struct weather local = {.environment = ENV_VALID, .pressure_tenths = 10123};
	dashboard_startup(&local);
	assert(draws == 1 && visible.force);
	dashboard_cycle(&local, false);
	assert(requests[0] == 1 && alarm == 2000);
	reply(CLOCK, 2);
	timeout(cycle.alarm_id);
	assert(requests[0] == 2 && alarm == 4000);
	timeout(cycle.alarm_id);
	assert(requests[4] == 1 && requests[2] == 1);
	outside_reply(1);
	for (unsigned i = 0; i < 4; i++)
		timeout(cycle.alarm_id);
	assert(draws == 2 && visible.inverted && !visible.date.day);

	seconds += 600;
	dashboard_cycle(&local, false);
	clock_reply(86400 + 21 * 3600 + 30 * 60);
	outside_reply(1);
	forecast_reply();
	assert(visible.date.day && visible.forecast.points[0].minute == 61);
	assert(store.history.valid[0] == 31 && !visible.outside_stale);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE));
	outside_reply(1);
	assert(!visible.force && visible.minute == 21 * 60 + 40);
	seconds += 1200;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE));
	unsigned before = draws;
	timeout(cycle.alarm_id);
	timeout(cycle.alarm_id);
	assert(draws == before && store.outside.stale && store.history.valid[1] == 19);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(!cycle.pending && draws == before);
	dashboard_cycle(&local, true);
	clock_reply(86400 + 22 * 3600 + 10 * 60);
	assert(cycle.pending == (BIT(OUTSIDE) | BIT(FORECAST)));
	outside_reply(2);
	forecast_reply();
	assert(draws == before + 1 && visible.force && !visible.outside_stale);
	assert(store.history.valid[0] == 19 && store.history.valid[1] == 19);
	seconds += 600;
	dashboard_cycle(&local, false);
	assert(!cycle.pending && draws == before + 1);
	seconds += 460 * 60;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(CLOCK));
	clock_reply(2 * 86400 + 6 * 3600);
	outside_reply(2);
	forecast_reply();
	assert(visible.force && draws == before + 2);
	test_dashboard_local();
	test_entity_and_stale();
	if (argc > 1)
		test_forecast_frame(argv[1]);
	test_clock();
	test_startup_forecast();
	test_retries();
	test_startup_replay();
	test_empty_forecast();
	test_quiet_startup();
	test_superseded_source();
	test_source_change();
	test_reconnect();
	test_last_empty_sensor();
	test_hourly_cache_miss();
	test_sequences();
	return 0;
}
