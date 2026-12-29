#ifndef FROSTBEE_BATTERY_H
#define FROSTBEE_BATTERY_H

#include <stdint.h>

static inline int32_t filtered_adc(const int16_t samples[5])
{
	int32_t sum = 0;
	int16_t low = samples[0], high = samples[0];

	for (int i = 0; i < 5; i++) {
		sum += samples[i];
		if (samples[i] < low) {
			low = samples[i];
		}
		if (samples[i] > high) {
			high = samples[i];
		}
	}
	return (sum - low - high) / 3;
}

/* Model-specific pack voltage in mV and Zigbee half-percent units. */
static inline uint8_t calculate_pct_from_lookup(int32_t mv)
{
	static const struct {
		int32_t mv;
		uint8_t pct;
	} curve[] = {
#ifdef FROSTBEE_DISPLAY
		{3250, 0}, {3500, 10}, {3650, 20}, {3700, 40}, {3750, 70},
		{3800, 100}, {3900, 140}, {4000, 170}, {4100, 200},
#else
		{2800, 0}, {3000, 20}, {3200, 60},
		{3300, 100}, {3400, 180}, {3450, 200},
#endif
	};

	if (mv <= curve[0].mv) {
		return 0;
	}

	for (unsigned int i = 1; i < sizeof(curve) / sizeof(curve[0]); i++) {
		if (mv <= curve[i].mv) {
			int32_t span = curve[i].mv - curve[i - 1].mv;
			int32_t rise = curve[i].pct - curve[i - 1].pct;

			int32_t delta = rise * (mv - curve[i - 1].mv);
#ifdef FROSTBEE_DISPLAY
			delta += span / 2;
#endif
			return curve[i - 1].pct + delta / span;
		}
	}

	return 200;
}

#endif
