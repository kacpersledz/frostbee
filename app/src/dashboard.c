// SPDX-License-Identifier: MIT
#include <zephyr/kernel.h>
#include <zephyr/drivers/hwinfo.h>
#include <zboss_api.h>
#include <zboss_api_addons.h>
#include "weather_display.h"

#define RETAINED_ADDRESS 0x2003f800
BUILD_ASSERT(DT_REG_ADDR(DT_CHOSEN(zephyr_sram)) + DT_REG_SIZE(DT_CHOSEN(zephyr_sram)) ==
	     RETAINED_ADDRESS);
static struct retained *const saved = (void *)RETAINED_ADDRESS;

enum request { CLOCK, OUTSIDE, FORECAST, REQUEST_COUNT };
static struct {
	struct weather *local;
	date_reference_t clock;
	int64_t period;
	uint32_t last_forecast;
	uint8_t pending, sequence[REQUEST_COUNT];
	bool retry, manual, sync, active, morning, fresh, startup, was_active;
} cycle = {.period = -1, .sync = true};

static time_t uptime(void)
{
	return k_uptime_get() / 1000;
}

static uint32_t utc(void)
{
	return cycle.clock.valid ? uptime() + cycle.clock.offset : 0;
}

static void submit(bool force)
{
	struct weather *w = cycle.local;
	uint32_t now = utc();

	expire_data(saved, now);
	w->date = date_at(&cycle.clock, uptime());
	w->outside = saved->outside.value;
	w->outside_stale = saved->outside.stale;
	w->forecast = forecast_valid(&saved->forecast, now) ? saved->forecast.row : (forecast_t){0};
	w->limit = saved->settings.limit;
	w->inverted = saved->settings.dark;
	w->force = force;
	chart_prepare(&w->charts, &saved->history);
	display_submit(*w);
}

void dashboard_startup(struct weather *local)
{
	uint32_t reason = 0;

	hwinfo_get_reset_cause(&reason);
	hwinfo_clear_reset_cause();
	restore(saved, (reason & RESET_SOFTWARE) && !(reason & RESET_POR));
	cycle.local = local;
	/* Uptime restarts at zero. Only a new Time reply can establish expiry. */
	cycle.startup = true;
	submit(true);
}

static void finish(void)
{
	uint32_t now = utc();
	struct weather *w = cycle.local;
	measurement_t local = {w->temperature, w->pressure_tenths, w->humidity};
	bool slot = now && (saved->history.version != HISTORY_VERSION ||
			    saved->history.last_slot != now / SLOT_SECONDS * SLOT_SECONDS);

	if (cycle.pending & BIT(OUTSIDE))
		saved->outside.stale = saved->outside.value.available != 0;
	if ((cycle.pending & BIT(FORECAST)) && !forecast_valid(&saved->forecast, now))
		cycle.last_forecast = 0;
	if (now)
		history_record(&saved->history, now, w->environment == ENV_VALID ? &local : NULL,
			       cycle.fresh ? saved->outside.value : (outside_t){0});
	else if (cycle.fresh)
		saved->outside.received = 0;
	expire_data(saved, now);
	seal(saved);
	if (cycle.active || cycle.manual)
		submit(slot || cycle.morning || cycle.manual);
	cycle.startup = false;
	cycle.pending = 0;
}

static void send_request(enum request id)
{
	static const uint8_t time_attrs[] = {0, 0, 2, 0, 3, 0, 4, 0, 5, 0};
	zb_bufid_t buf = zb_buf_get_out();
	zb_addr_u dest = {.addr_short = 0};
	uint16_t cluster = id == CLOCK ? 0x000a : 0xfc71;
	uint8_t seq = cycle.sequence[id] + (cycle.retry ? 2 : 0);

	if (buf == ZB_BUF_INVALID)
		return;
	uint8_t *p = ZB_ZCL_START_PACKET(buf);
	if (id == CLOCK) {
		*p++ = 0x10;
		*p++ = seq;
		*p++ = 0;
		memcpy(p, time_attrs, sizeof(time_attrs));
		p += sizeof(time_attrs);
	} else {
		*p++ = 0x15;
		*p++ = 0xf1;
		*p++ = 0xff;
		*p++ = seq;
		*p++ = id == OUTSIDE ? 4 : 2;
		if (id == OUTSIDE)
			*p++ = 1;
	}
	if (zb_zcl_finish_and_send_packet(buf, p, &dest, ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
					  1, 1, ZB_AF_HA_PROFILE_ID, cluster, NULL) != RET_OK)
		zb_buf_free(buf);
}

static void timeout(zb_uint8_t unused);
static void sources(void);

static void advance(void)
{
	if (cycle.pending & BIT(CLOCK)) {
		cycle.pending = 0;
		sources();
	} else {
		finish();
	}
}

static void timeout(zb_uint8_t unused)
{
	ARG_UNUSED(unused);
	if (!cycle.pending)
		return;
	if (!cycle.retry && ZB_JOINED()) {
		cycle.retry = true;
		for (int i = 0; i < REQUEST_COUNT; i++)
			if (cycle.pending & BIT(i))
				send_request(i);
		if (ZB_SCHEDULE_APP_ALARM(timeout, 0, ZB_MILLISECONDS_TO_BEACON_INTERVAL(4000)) == RET_OK)
			return;
	}
	advance();
}

static void request(uint8_t mask)
{
	cycle.pending = mask;
	cycle.retry = false;
	for (int i = 0; i < REQUEST_COUNT; i++) {
		if (mask & BIT(i)) {
			cycle.sequence[i] = ZB_ZCL_GET_SEQ_NUM();
			/* Reserve the retry TSN too. */
			(void)ZB_ZCL_GET_SEQ_NUM();
			(void)ZB_ZCL_GET_SEQ_NUM();
			send_request(i);
		}
	}
	if (ZB_SCHEDULE_APP_ALARM(timeout, 0, ZB_MILLISECONDS_TO_BEACON_INTERVAL(2000)) != RET_OK)
		advance();
}

static bool daytime(void)
{
	return !cycle.clock.valid ||
	       active_hours(saved->settings, local_seconds(&cycle.clock, uptime()) / 60 % 1440);
}

static void sources(void)
{
	uint32_t now = utc();
	int64_t period = active_period(saved->settings, local_seconds(&cycle.clock, uptime()));
	cycle.active = daytime();
	cycle.morning = cycle.active && (!cycle.was_active || period != cycle.period);
	if (!cycle.manual) {
		cycle.was_active = cycle.active;
		if (cycle.active)
			cycle.period = period;
	}
	if (!cycle.active && !cycle.manual &&
	    saved->history.last_slot / SLOT_SECONDS == now / SLOT_SECONDS) {
		finish();
		return;
	}
	uint8_t mask = BIT(OUTSIDE);
	if (cycle.manual || cycle.morning || (cycle.active &&
	    (!cycle.last_forecast || now < cycle.last_forecast || now - cycle.last_forecast >= 3600))) {
		mask |= BIT(FORECAST);
		if (!cycle.manual)
			cycle.last_forecast = now;
	}
	request(mask);
}

void dashboard_cancel(void)
{
	if (cycle.pending) {
		ZB_SCHEDULE_APP_ALARM_CANCEL(timeout, 0);
		if (cycle.pending & BIT(FORECAST))
			cycle.last_forecast = 0;
	}
	cycle.pending = 0;
}

void dashboard_cycle(struct weather *local, bool manual)
{
	dashboard_cancel();
	cycle.local = local;
	cycle.manual = manual;
	cycle.fresh = false;
	if (manual || cycle.sync || (daytime() && (!cycle.was_active ||
	    active_period(saved->settings, local_seconds(&cycle.clock, uptime())) != cycle.period))) {
		cycle.sync = true;
		request(BIT(CLOCK));
	} else {
		sources();
	}
}

static zb_uint8_t response(zb_bufid_t buf)
{
	const zb_zcl_parsed_hdr_t *h = ZB_BUF_GET_PARAM(buf, zb_zcl_parsed_hdr_t);
	const uint8_t *p = zb_buf_begin(buf);
	size_t len = zb_buf_len(buf);
	enum request id;

	if (h->addr_data.common_data.source.u.short_addr || h->addr_data.common_data.src_endpoint != 1 ||
	    h->cmd_direction != ZB_ZCL_FRAME_DIRECTION_TO_CLI)
		return ZB_FALSE;
	if (h->cluster_id == 0x000a && h->is_common_command && !h->is_manuf_specific && h->cmd_id == 1)
		id = CLOCK;
	else if (h->cluster_id == 0xfc71 && !h->is_common_command && h->is_manuf_specific &&
		 h->manuf_specific == 0xfff1 && (h->cmd_id == 5 || h->cmd_id == 3))
		id = h->cmd_id == 5 ? OUTSIDE : FORECAST;
	else
		return ZB_FALSE;

	uint8_t seq = cycle.sequence[id];
	if (!(cycle.pending & BIT(id)) ||
	    (seq != h->seq_number && (!cycle.retry || (uint8_t)(seq + 2) != h->seq_number)))
		goto consumed;
	if (id == CLOCK) {
		if (!date_initialize(&cycle.clock, p, len, uptime()))
			goto consumed;
		cycle.sync = false;
		expire_data(saved, utc());
		if (saved->history.last_slot > utc() || utc() - saved->history.last_slot > 86400)
			saved->history = (measurements_t){.pressure_change = INT16_MIN};
		seal(saved);
		if (cycle.startup && forecast_valid(&saved->forecast, utc()))
			submit(false);
	} else if (id == OUTSIDE) {
		if (!decode_dashboard(saved, p, len, utc()))
			goto consumed;
		cycle.fresh = true;
		seal(saved);
	} else {
		if (len != 37 || !decode_forecast(&saved->forecast, p, utc()))
			goto consumed;
		seal(saved);
	}
	cycle.pending &= ~BIT(id);
	if (!cycle.pending) {
		ZB_SCHEDULE_APP_ALARM_CANCEL(timeout, 0);
		if (id == CLOCK)
			sources();
		else
			finish();
	}
consumed:
	zb_buf_free(buf);
	return ZB_TRUE;
}

void dashboard_register(void)
{
	ZB_AF_SET_ENDPOINT_HANDLER(1, response);
}
