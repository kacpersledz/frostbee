// SPDX-License-Identifier: MIT
#pragma once
#include "chart.h"
#include "forecast.h"
#include "date.h"
#include <stddef.h>

struct settings {
	uint64_t source;
	uint16_t start, end, limit; /* Retained ABI, limit used only on WD_1. */
	bool dark;
};

struct outside_cache {
	outside_t value;
	uint32_t received;
	uint8_t stale; /* OUTSIDE_* mask, same offset as legacy bool */
};

struct forecast_cache {
	forecast_t row;
	uint32_t received, expires;
};

/* Fixed record boundaries let independent versions survive a rollback. */
struct retained {
	measurements_t history;
	uint32_t history_crc;
	uint8_t reserved[476];
	struct settings settings;
	uint32_t settings_crc;
	struct outside_cache outside;
	uint32_t outside_crc;
	struct forecast_cache forecast;
	uint32_t forecast_crc;
	/* Append new metadata after the original records. Bind it to the
	 * forecast checksum so a rollback cannot leave a mismatched source. */
	uint32_t entity, entity_crc;
	/* Keep the original settings record and checksum readable on rollback. */
	uint8_t clock_enabled;
	uint32_t clock_crc;
	uint32_t humidity_received;
};

_Static_assert(offsetof(struct retained, history_crc) == 544, "history CRC ABI");
_Static_assert(offsetof(struct retained, settings) == 1024, "history ABI");
_Static_assert(offsetof(struct retained, outside) == 1044, "settings ABI");
_Static_assert(offsetof(struct retained, forecast) == 1064, "outside ABI");
_Static_assert(offsetof(struct retained, entity) == 1112, "forecast ABI");
_Static_assert(offsetof(struct retained, settings_crc) == 1040, "settings CRC ABI");
_Static_assert(offsetof(struct retained, outside_crc) == 1060, "outside CRC ABI");
_Static_assert(offsetof(struct retained, forecast_crc) == 1108, "forecast CRC ABI");
_Static_assert(offsetof(struct retained, entity_crc) == 1116, "entity CRC ABI");
_Static_assert(offsetof(struct retained, clock_enabled) == 1120, "clock ABI");
_Static_assert(offsetof(struct retained, clock_crc) == 1124, "clock CRC ABI");
_Static_assert(offsetof(struct retained, humidity_received) == 1128, "humidity ABI");
_Static_assert(sizeof(struct retained) <= 2048, "retained capacity");

#define DEFAULT_SETTINGS ((struct settings){.start = 360, .end = 1320, .limit = 10})

static inline bool active_hours(struct settings s, unsigned minute)
{
	if (s.start < s.end)
		return minute >= s.start && minute < s.end;
	return minute >= s.start || minute < s.end;
}

static inline int64_t active_period(struct settings s, time_t local)
{
	return ((int64_t)local - s.start * 60) / 86400;
}

static inline uint16_t little16(const uint8_t *p)
{
	return p[0] | (p[1] << 8);
}

static inline uint32_t little32(const uint8_t *p)
{
	return little16(p) | ((uint32_t)little16(p + 2) << 16);
}

static inline bool decode_forecast(struct forecast_cache *cache, const uint8_t *p, uint32_t now)
{
	uint16_t ttl = little16(p);
	if (!now || ttl > FORECAST_MAX_TTL || now > UINT32_MAX - ttl)
		return false;
	struct forecast_cache result = {.received = now, .expires = now + ttl};
	bool any = false;
	for (unsigned i = 0; i < FORECAST_COUNT; i++) {
		p += i ? 7 : 2;
		uint16_t minute = little16(p), rain = little16(p + 5);
		int16_t temperature = little16(p + 3);
		if (temperature != INT16_MIN && (temperature < -1270 || temperature > 1270))
			return false;
		if (minute == UINT16_MAX) {
			if (p[2] || temperature != INT16_MIN || rain != UINT16_MAX)
				return false;
			continue;
		}
		if (minute >= 1440 || p[2] > 15 || (rain != UINT16_MAX && rain > 9999))
			return false;
		result.row.points[i] = (forecast_point_t){minute + 1, rain, temperature, p[2]};
		any = true;
	}
	if (any != (ttl != 0))
		return false;
	*cache = result;
	return true;
}

static inline void clear_outside(struct retained *r)
{
	r->outside = (struct outside_cache){0};
	r->humidity_received = 0;
	for (unsigned i = 0; i < SLOTS; i++)
		r->history.valid[i] &= ~((1 << OUT_TEMP) | (1 << OUT_RH));
}

/* Replies carry settings and readings. The 25-byte format adds clock
 * visibility after the 24-byte theme and source format. *fresh receives the
 * availability bits this reply contributes to history; false rejects the
 * frame. A configured sensor answering without usable values keeps the
 * previous valid snapshot visible and flags it stale. */
static inline bool decode_dashboard(struct retained *r, const uint8_t *p, size_t len,
				    uint32_t now, uint8_t *fresh)
{
	if ((len != 19 && len != 20 && len != 23 && len != 24 && len != 25) || p[0] > 3)
		return false;
	struct settings s = r->settings;
	s.start = little16(p + 5);
	s.end = little16(p + 7);
	if (s.start >= 1440)
		s.start = 360;
	if (s.end >= 1440)
		s.end = 1320;
#ifndef FROSTBEE_SSD1683
	s.limit = little16(p + 9);
#endif
	memcpy(&s.source, p + 11, 8);
	bool source_changed = s.source != r->settings.source;
	if (source_changed)
		clear_outside(r);
	bool has_dark = len == 20 || len >= 24;
	bool has_entity = len >= 23;
	if (has_dark && p[19] <= 1)
		s.dark = p[19];
	if (has_entity) {
		const uint8_t *e = p + (has_dark ? 20 : 19);
		uint32_t entity = little32(e);
		if (!entity || entity != r->entity)
			r->forecast = (struct forecast_cache){0};
		r->entity = entity;
	}
	if (len == 25 && p[24] <= 1)
		r->clock_enabled = p[24];
	r->settings = s;
	outside_t value = {.available = s.source ? p[0] : 0};
	value.temperature_outside = little16(p + 1);
	value.humidity_outside = little16(p + 3);
	if (value.temperature_outside < -27315)
		value.available &= ~OUTSIDE_TEMPERATURE;
	if (value.humidity_outside > 10000)
		value.available &= ~OUTSIDE_HUMIDITY;
	if (value.available & OUTSIDE_TEMPERATURE) {
		r->outside.value.temperature_outside = value.temperature_outside;
		r->outside.received = now;
	}
	if (value.available & OUTSIDE_HUMIDITY) {
		r->outside.value.humidity_outside = value.humidity_outside;
		r->humidity_received = now;
	}
	r->outside.value.available |= value.available;
	r->outside.stale = r->outside.value.available & ~value.available;
	*fresh = value.available;
	return true;
}

static inline bool forecast_valid(const struct forecast_cache *f, uint32_t now)
{
	return now && f->received && f->received <= now && now < f->expires &&
	       f->expires - f->received <= FORECAST_MAX_TTL;
}

static inline void expire_data(struct retained *r, uint32_t now)
{
	if (!now)
		return;
	if (!forecast_valid(&r->forecast, now))
		r->forecast = (struct forecast_cache){0};
	uint32_t *received[] = {&r->outside.received, &r->humidity_received};
	for (unsigned i = 0; i < 2; i++) {
		if (!(r->outside.value.available & (1u << i)))
			continue;
		if (!*received[i])
			*received[i] = now;
		if (*received[i] > now || now - *received[i] >= SLOTS * SLOT_SECONDS)
			r->outside.value.available &= ~(1u << i);
	}
	r->outside.stale &= r->outside.value.available;
}

static inline uint32_t record_crc(const void *data, size_t len, uint32_t version)
{
	const uint8_t *p = data;
	uint32_t crc = version;
	while (len--) {
		crc ^= *p++;
		for (int bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
	}
	return ~crc;
}

#define CHECKSUM(r, field, version) record_crc(&(r)->field, sizeof((r)->field), version)

/* V1 firmware rejects V2 rather than reading a mask as a bool. */
static inline uint32_t outside_checksum(struct retained *r)
{
	uint32_t seed = CHECKSUM(r, humidity_received, 0x57444f02);
	return CHECKSUM(r, outside, seed ^ r->settings_crc);
}

static inline void seal(struct retained *r)
{
	r->history_crc = CHECKSUM(r, history, HISTORY_VERSION);
	r->settings_crc = CHECKSUM(r, settings, 0x57445302);
	r->outside_crc = outside_checksum(r);
	r->forecast_crc = CHECKSUM(r, forecast, 0x57444602);
	r->entity_crc = CHECKSUM(r, entity, r->forecast_crc ^ 0x57444501);
	r->clock_crc = CHECKSUM(r, clock_enabled, r->settings_crc ^ 0x57444301);
}

static inline void restore(struct retained *r, bool software_reset)
{
	if (!software_reset)
		memset(r, 0, sizeof(*r));
	if (r->history_crc != CHECKSUM(r, history, HISTORY_VERSION) ||
	    !history_compatible(&r->history, UINT32_MAX)) {
		r->history = (measurements_t){.pressure_change = INT16_MIN};
	}
	if (r->clock_enabled > 1 || r->clock_crc != CHECKSUM(r, clock_enabled, r->settings_crc ^ 0x57444301))
		r->clock_enabled = 0;
	if (r->settings_crc != CHECKSUM(r, settings, 0x57445302) ||
	    r->settings.start >= 1440 || r->settings.end >= 1440) {
		r->settings = DEFAULT_SETTINGS;
		r->clock_enabled = 0;
		clear_outside(r);
	}
	bool valid = r->outside_crc == outside_checksum(r);
	if (!valid && r->outside_crc == CHECKSUM(r, outside, 0x57444f01) && r->outside.stale <= 1) {
		r->humidity_received = r->outside.received;
		r->outside.stale = r->outside.stale ? r->outside.value.available : 0;
		valid = true;
	}
	if (!valid || r->outside.value.available > 3 || !r->settings.source ||
	    (r->outside.stale & ~r->outside.value.available)) {
		r->outside = (struct outside_cache){0};
		r->humidity_received = 0;
	}
	if (r->forecast_crc != CHECKSUM(r, forecast, 0x57444602) ||
	    r->entity_crc != CHECKSUM(r, entity, r->forecast_crc ^ 0x57444501)) {
		r->forecast = (struct forecast_cache){0};
		r->entity = 0;
	}
	seal(r);
}
