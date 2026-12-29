// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

struct query {
	uint8_t op, len, page;
	const char *purpose;
};

static const struct query queries[] = {
	{0x2f, 1, 32, "status"},
	{0x2d, 8, 31, "options A-H prefix (Rev1 lists 11)"},
	{0x2e, 10, 31, "OTP user ID"},
	{0x1b, 1, 27, "temperature register (POR 7F, no measurement)"},
};

// Backend edges include a settling delay. Leave clock high on the last bit.
static bool transmit(uint8_t byte)
{
	for (int bit = 7; bit >= 0; --bit) {
		bool value = (byte >> bit) & 1;
		line(SDA, value);
		if (sample() != value)
			return false;
		line(SCK, true);
		if (bit)
			line(SCK, false);
	}
	return true;
}

static bool transfer(uint8_t op, uint8_t *data, unsigned len)
{
	line(DC, false);
	drive(true);
	line(CS, false);
	bool ok = transmit(op);
	if (ok && data) {
		// Fig 6-2. Release after D0 hold, before falling edge launches D7.
		drive(false);
		line(DC, true);
		for (unsigned i = 0; i < len; ++i) {
			uint8_t byte = 0;
			for (int bit = 7; bit >= 0; --bit) {
				line(SCK, false);
				line(SCK, true);
				byte |= sample() << bit;
			}
			data[i] = byte;
		}
		line(SCK, false);
	} else if (ok) {
		line(DC, true);
		line(SCK, false);
		ok = transmit(0x03); // 10=03 deep sleep only
		line(SCK, false);
	}
	line(CS, true);
	drive(false);
	line(DC, true);
	return ok;
}

static bool uniform(const uint8_t *p, unsigned n, uint8_t value)
{
	for (unsigned i = 0; i < n; ++i)
		if (p[i] != value)
			return false;
	return true;
}

static bool investigate(void)
{
	uint8_t baseline[sizeof(queries) / sizeof(*queries)][10];
	for (unsigned pass = 0; pass < 2; ++pass) {
		if (!reset_ready())
			return false;
		for (unsigned i = 0; i < sizeof(queries) / sizeof(*queries); ++i) {
			const struct query *q = &queries[i];
			for (unsigned repeat = 0; repeat < 2; ++repeat) {
				uint8_t raw[10];
				if (busy() || !transfer(q->op, raw, q->len))
					return false;
				bool first = !pass && !repeat;
				if (first)
					memcpy(baseline[i], raw, q->len);
				bool same = !memcmp(baseline[i], raw, q->len);
				bool blank = uniform(raw, q->len, 0) || uniform(raw, q->len, 255);
				report(q, raw, first, same, blank);
				if (!same || (q->op == 0x2f && raw[0] != 1))
					return false;
			}
		}
	}
	return !busy() && transfer(0x10, NULL, 0);
}
