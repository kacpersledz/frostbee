// SPDX-License-Identifier: MIT
#include <assert.h>
#include "weather_display.h"

static struct retained store;
static struct retained *saved = &store;
static struct weather visible;
static unsigned draws, requests[5], alarm;
static uint8_t packet[64], sequence, payload[40];
static unsigned length;
static int64_t seconds;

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
#define k_uptime_get() (seconds * 1000)
#define ZB_JOINED() true
#define ZB_BUF_INVALID 0
#define zb_buf_get_out() 1
#define zb_buf_free(b) ((void)(b))
#define zb_buf_begin(b) payload
#define zb_buf_len(b) length
#define ZB_BUF_GET_PARAM(b, t) (&header)
#define ZB_ZCL_GET_SEQ_NUM() (sequence++)
#define ZB_ZCL_START_PACKET(b) packet
#define ZB_ZCL_FRAME_DIRECTION_TO_CLI 1
#define ZB_AF_SET_ENDPOINT_HANDLER(ep, fn) ((void)(fn))
#define ZB_MILLISECONDS_TO_BEACON_INTERVAL(ms) (ms)
#define ZB_SCHEDULE_APP_ALARM(fn, arg, ms) (alarm = (ms), 0)
#define ZB_SCHEDULE_APP_ALARM_CANCEL(fn, arg) (alarm = 0)
#define ZB_TRUE 1
#define ZB_FALSE 0
#define RET_OK 0
#define ZB_APS_ADDR_MODE_16_ENDP_PRESENT 2
#define ZB_AF_HA_PROFILE_ID 0x104
#define zb_zcl_finish_and_send_packet(b, p, dest, mode, ep, src, prof, cluster, cb) \
	((void)(dest), send((p) - packet, cluster))

static int send(size_t len, unsigned cluster)
{
	if (cluster == 0x000a) {
		assert(len == 13 && packet[0] == 0x10 && packet[2] == 0);
		requests[0]++;
	} else {
		assert(cluster == 0xfc71 && packet[0] == 0x15 && packet[1] == 0xf1 && packet[2] == 0xff);
		assert((packet[4] == 2 && len == 5) || (packet[4] == 4 && len == 6 && packet[5] == 1));
		requests[packet[4]]++;
	}
	return 0;
}

void display_submit(struct weather w)
{
	visible = w;
	draws++;
}

#include "cycle.h"

static void reply(enum request id, unsigned size)
{
	header = (zb_zcl_parsed_hdr_t){
		.cluster_id = id == CLOCK ? 10 : 0xfc71,
		.manuf_specific = 0xfff1, .cmd_direction = 1,
		.is_common_command = id == CLOCK, .is_manuf_specific = id != CLOCK,
		.cmd_id = id == CLOCK ? 1 : id == OUTSIDE ? 5 : 3,
		.seq_number = cycle.sequence[id],
	};
	header.addr_data.common_data.src_endpoint = 1;
	length = size;
	assert(response(1));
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

static void forecast_reply(void)
{
	const uint8_t data[] = {0x10, 0x0e, 60, 0, 1, 20, 0, 0, 0};
	memcpy(payload, data, sizeof(data));
	for (unsigned i = 9; i < 37; i += 7)
		memcpy(payload + i, "\xff\xff\0\0\x80\xff\xff", 7);
	reply(FORECAST, 37);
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
	restore(&r, false);
	assert(!r.settings.dark);
}

int main(void)
{
	test_history();
	test_retention();
	struct settings overnight = {.start = 1320, .end = 360};
	assert(active_hours(overnight, 0) && active_hours(overnight, 1320));
	assert(!active_hours(overnight, 360));
	assert(active_hours((struct settings){0}, 800));
	date_reference_t dst = {.valid = true, .start = 100, .end = 200, .shift = 3600};
	assert(local_seconds(&dst, 100) - local_seconds(&dst, 99) == 3601);
	assert(local_seconds(&dst, 201) - local_seconds(&dst, 200) == -3599);

	struct weather local = {.environment = ENV_VALID, .pressure_tenths = 10123};
	dashboard_startup(&local);
	assert(draws == 1 && visible.force);
	dashboard_cycle(&local, false);
	assert(requests[0] == 1 && alarm == 2000);
	reply(CLOCK, 2);
	timeout(0);
	assert(requests[0] == 2 && alarm == 4000);
	timeout(0);
	assert(requests[4] == 1 && requests[2] == 1);
	outside_reply(1);
	timeout(0);
	timeout(0);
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
	assert(!visible.force);
	seconds += 1200;
	dashboard_cycle(&local, false);
	assert(cycle.pending == BIT(OUTSIDE));
	unsigned before = draws;
	timeout(0);
	timeout(0);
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
}
