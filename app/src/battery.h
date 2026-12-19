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

/* LiFePO4 1SxP pack voltage in mV and Zigbee half-percent units. */
static inline uint8_t calculate_pct_from_lookup(int32_t mv)
{
	static const struct {
		int32_t mv;
		uint8_t pct;
	} curve[] = {
		{2800, 0}, {2900, 10}, {3000, 20}, {3100, 35}, {3200, 55},
		{3250, 70}, {3300, 90}, {3350, 120}, {3400, 160},
		{3500, 190}, {3650, 200},
	};

	if (mv <= curve[0].mv) {
		return 0;
	}

	for (unsigned int i = 1; i < sizeof(curve) / sizeof(curve[0]); i++) {
		if (mv <= curve[i].mv) {
			int32_t span = curve[i].mv - curve[i - 1].mv;
			int32_t rise = curve[i].pct - curve[i - 1].pct;

			return curve[i - 1].pct + rise * (mv - curve[i - 1].mv) / span;
		}
	}

	return 200;
}

#endif
