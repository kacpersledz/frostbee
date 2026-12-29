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
	int64_t period, sample_due;
	uint32_t forecast_due;
	uint8_t pending, sequence[REQUEST_COUNT], alarm_id;
	uint8_t minute_id;
	bool minute_armed, ota, source_known;
	uint8_t retry, outstanding[REQUEST_COUNT];
	bool forecast_retry, manual, sync, active, morning, startup, was_active;
	uint8_t fresh;
} cycle = {.period = -1, .sync = true};

static time_t uptime(void)
{
	return k_uptime_get() / 1000;
}

static uint32_t utc(void)
{
	return cycle.clock.valid ? uptime() + cycle.clock.offset : 0;
}

static void update_header(struct weather *w)
{
	time_t tick = uptime();
	w->clock_enabled = saved->clock_enabled;
	w->date = date_at(&cycle.clock, tick);
	w->minute = w->date.day ? local_seconds(&cycle.clock, tick) / 60 % 1440 : 0;
	w->ota = cycle.ota;
}

static void submit(bool force)
{
	struct weather *w = cycle.local;
	uint32_t now = utc();
	update_header(w);
	w->outside = saved->outside.value;
	w->outside_stale = saved->outside.stale;
	w->forecast = forecast_valid(&saved->forecast, now) ? saved->forecast.row : (forecast_t){0};
#ifndef FROSTBEE_SSD1683
	w->limit = saved->settings.limit;
#endif
	w->inverted = saved->settings.dark;
	w->force = force;
	w->header_only = false;
	chart_prepare(&w->charts, &saved->history);
	display_submit(*w);
}

static bool daytime(void)
{
	return !cycle.clock.valid ||
	       active_hours(saved->settings, local_seconds(&cycle.clock, uptime()) / 60 % 1440);
}

static void minute_tick(zb_uint8_t token);

void dashboard_sample_due(unsigned delay_ms)
{
	cycle.sample_due = k_uptime_get() + delay_ms;
}

static void schedule_minute(void)
{
	if (!saved->clock_enabled || !cycle.clock.valid || cycle.ota || cycle.pending)
		return;

	int64_t now = k_uptime_get();
	time_t local = local_seconds(&cycle.clock, now / 1000);
	int delay = 60 - local % 60;
	if (!active_hours(saved->settings, local / 60 % 1440)) {
		/* One wake at the next opening, even if it falls between sensor cycles. */
		delay = (saved->settings.start * 60 + 86400 - local % 86400) % 86400;
	}
	/* Re-evaluate the local boundary if DST changes before the timer fires. */
	uint32_t current = now / 1000 + cycle.clock.offset;
	uint32_t transition = current < cycle.clock.start ? cycle.clock.start : cycle.clock.end + 1;
	if (cycle.clock.shift && transition > current && transition - current < (uint32_t)delay)
		delay = transition - current;

	unsigned ms = delay * 1000 - now % 1000;
	/* A coincident regular cycle owns the draw, including its new readings. */
	if (cycle.sample_due >= now + ms && cycle.sample_due <= now + ms + 1000)
		return;
	cycle.minute_id = (cycle.minute_id + 1) % 254;
	cycle.minute_armed = ZB_SCHEDULE_APP_ALARM(minute_tick, cycle.minute_id,
						  ZB_MILLISECONDS_TO_BEACON_INTERVAL(ms)) == RET_OK;
}

static void submit_header(void)
{
	update_header(cycle.local);
	cycle.local->force = false;
	cycle.local->header_only = true;
	display_submit(*cycle.local);
}

static void minute_tick(zb_uint8_t token)
{
	if (!cycle.minute_armed || cycle.minute_id != token)
		return;
	cycle.minute_armed = false;
	if (daytime())
		submit_header();
	schedule_minute();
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
		saved->outside.stale = saved->outside.value.available;
	/* A missed startup exchange gets another chance on the next regular cycle. */
	if (cycle.startup && (cycle.pending & BIT(FORECAST)) && !cycle.forecast_retry &&
	    !forecast_valid(&saved->forecast, now))
		cycle.forecast_due = 0;
	expire_data(saved, now);
	outside_t out = saved->outside.value;
	out.available &= cycle.fresh;
	if (now)
		history_record(&saved->history, now, w->environment == ENV_VALID ? &local : NULL, out);
	seal(saved);
	if (daytime() || cycle.manual)
		submit(slot || cycle.morning || cycle.manual);
	cycle.startup = false;
	cycle.pending = 0;
	schedule_minute();
}

/* Send completion owns only its buffer. A late confirmation can arrive
 * after cancellation or a response and must not advance a newer cycle. */
static void sent(zb_uint8_t buf)
{
	if (buf != ZB_BUF_INVALID)
		zb_buf_free(buf);
}

static void send_request(enum request id)
{
	static const uint8_t time_attrs[] = {0, 0, 2, 0, 3, 0, 4, 0, 5, 0};
	zb_bufid_t buf = zb_buf_get_out();
	zb_addr_u dest = {.addr_short = 0};
	uint16_t cluster = id == CLOCK ? 0x000a : 0xfc71;
	uint8_t seq = cycle.sequence[id] + 2 * cycle.retry;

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
			*p++ = 1; /* theme */
		*p++ = 1; /* source identity and absolute expiry */
		if (id == OUTSIDE)
			*p++ = 1; /* optional clock */
	}
	if (zb_zcl_finish_and_send_packet(buf, p, &dest, ZB_APS_ADDR_MODE_16_ENDP_PRESENT,
					  1, 1, ZB_AF_HA_PROFILE_ID, cluster, sent) != RET_OK)
		zb_buf_free(buf);
	else
		cycle.outstanding[id] |= BIT(cycle.retry);
}

static void timeout(zb_uint8_t token);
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

/* Four startup transmissions including the initial send. retry counts only resends. */
static unsigned retry_limit(void)
{
	return cycle.startup && !cycle.manual && !(cycle.pending & BIT(CLOCK)) ? 3 : 1;
}

static void timeout(zb_uint8_t token)
{
	if (!cycle.pending || token != cycle.alarm_id)
		return;
	if (cycle.retry < retry_limit() && ZB_JOINED()) {
		cycle.retry++;
		for (int i = 0; i < REQUEST_COUNT; i++)
			if (cycle.pending & BIT(i))
				send_request(i);
		if (ZB_SCHEDULE_APP_ALARM(timeout, ++cycle.alarm_id, ZB_MILLISECONDS_TO_BEACON_INTERVAL(4000)) == RET_OK)
			return;
	}
	advance();
}

static void request(uint8_t mask)
{
	cycle.pending = mask;
	cycle.source_known = false;
	cycle.retry = 0;
	for (int i = 0; i < REQUEST_COUNT; i++) {
		if (mask & BIT(i)) {
			cycle.outstanding[i] = 0;
			cycle.sequence[i] = ZB_ZCL_GET_SEQ_NUM();
			/* Reserve every other TSN as before, including across wrap. */
			for (unsigned j = 0; j < 2 * retry_limit(); j++)
				(void)ZB_ZCL_GET_SEQ_NUM();
			send_request(i);
		}
	}
	if (ZB_SCHEDULE_APP_ALARM(timeout, ++cycle.alarm_id, ZB_MILLISECONDS_TO_BEACON_INTERVAL(2000)) != RET_OK)
		advance();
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
	/* Keep the regular phase independent of button requests and empty rows. */
	bool due = now >= cycle.forecast_due || (saved->forecast.expires && now >= saved->forecast.expires);
	if (cycle.manual || (cycle.active && (cycle.morning || due || cycle.forecast_retry))) {
		mask |= BIT(FORECAST);
		if (!cycle.manual && now)
			cycle.forecast_due = now + 3600 - local_seconds(&cycle.clock, uptime()) % 3600;
	}
	request(mask);
}

/* During outages and OTA, record local samples without Zigbee traffic. */
void dashboard_local(struct weather *values)
{
	measurement_t local = {values->temperature, values->pressure_tenths, values->humidity};
	uint32_t now;

	dashboard_cancel();
	cycle.local = values;
	cycle.manual = false;
	cycle.fresh = false;
	now = utc();
	if (now)
		history_record(&saved->history, now, values->environment == ENV_VALID ? &local : NULL,
			       (outside_t){0});
	if (!cycle.ota)
		saved->outside.stale = saved->outside.value.available;
	expire_data(saved, now);
	seal(saved);
	if (!cycle.ota && daytime())
		submit(false);
	schedule_minute();
}

void dashboard_ota(bool enabled)
{
	if (cycle.ota == enabled)
		return;
	dashboard_cancel();
	cycle.ota = enabled;
	/* Keep the last displayed snapshot, even during quiet hours. */
	submit_header();
	schedule_minute();
}

void dashboard_cancel(void)
{
	if (cycle.minute_armed) {
		cycle.minute_armed = false;
		ZB_SCHEDULE_APP_ALARM_CANCEL(minute_tick, cycle.minute_id);
	}
	if (cycle.pending) {
		ZB_SCHEDULE_APP_ALARM_CANCEL(timeout, cycle.alarm_id);
		if (cycle.pending & BIT(FORECAST))
			cycle.forecast_due = 0;
	}
	cycle.pending = 0;
}

void dashboard_cycle(struct weather *local, bool manual)
{
	if (cycle.ota)
		return;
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

	uint8_t delta = h->seq_number - cycle.sequence[id];
	if (!(cycle.pending & BIT(id)) || (delta & 1) || delta > 2 * cycle.retry ||
	    !(cycle.outstanding[id] & BIT(delta / 2)))
		goto consumed;
	/* Once a reply supplies source information, older attempts must not
	 * undo it while this request remains pending for missing values. */
	uint8_t newer = cycle.outstanding[id] & ~(BIT(delta / 2 + 1) - 1);
	if (id == CLOCK) {
		if (!date_initialize(&cycle.clock, p, len, uptime()))
			goto consumed;
		cycle.sync = false;
		expire_data(saved, utc());
		if (saved->history.last_slot > utc() || utc() - saved->history.last_slot > 86400)
			saved->history = (measurements_t){.pressure_change = INT16_MIN};
		seal(saved);
		if (cycle.startup && daytime() && forecast_valid(&saved->forecast, utc()))
			submit(false);
	} else if (id == OUTSIDE) {
		uint8_t fresh;
		uint32_t old_entity = saved->entity;
		if (!decode_dashboard(saved, p, len, utc(), &fresh))
			goto consumed;
		cycle.outstanding[id] = newer;
		cycle.fresh = fresh;
		cycle.source_known = len >= 23;
		if (cycle.source_known && !saved->entity) {
			cycle.forecast_retry = false;
			cycle.pending &= ~BIT(FORECAST);
		}
		if (old_entity != saved->entity && !(cycle.pending & BIT(FORECAST)) && saved->entity)
			cycle.forecast_due = 0;
		seal(saved);
		/* Settings are usable even while a configured sensor has no data. */
		if (cycle.startup && !cycle.manual && saved->settings.source && !fresh &&
		    (newer || cycle.retry < retry_limit()))
			goto consumed;
	} else {
		struct forecast_cache row;
		uint32_t now = utc();
		if ((len != 37 && len != 45) || !decode_forecast(&row, p, now))
			goto consumed;
		if (len == 45) {
			uint32_t entity = little32(p + 37);
			uint32_t expires = little32(p + 41);
			if (cycle.source_known && entity != saved->entity) {
				cycle.forecast_retry = true;
				goto consumed;
			}
			if (row.expires != now) {
				if (!entity || expires <= now || expires - now > FORECAST_MAX_TTL)
					goto consumed;
				row.expires = expires;
			} else if (expires) {
				goto consumed;
			}
			saved->entity = entity;
		}
		cycle.outstanding[id] = newer;
		cycle.forecast_retry = row.expires == now && saved->entity;
		saved->forecast = row.expires == now ? (struct forecast_cache){0} : row;
		seal(saved);
		/* Retained MQTT replay may still be in progress at startup.
		 * Otherwise the next active sample owns the retry. */
		if (cycle.startup && !cycle.manual && cycle.forecast_retry &&
		    (newer || cycle.retry < retry_limit()))
			goto consumed;
	}
	cycle.pending &= ~BIT(id);
	if (!cycle.pending) {
		ZB_SCHEDULE_APP_ALARM_CANCEL(timeout, cycle.alarm_id);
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
