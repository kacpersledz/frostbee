#include <assert.h>
#include "battery.h"
#include <stdlib.h>

static int compare(const void *a, const void *b)
{
	return *(const int16_t *)a - *(const int16_t *)b;
}

static void test_filter(void)
{
	const int16_t edges[] = {INT16_MIN, -2, -1, 0, 1, 2, INT16_MAX};
	uint32_t seed = 72;

	for (int n = 0; n < 16807 + 100000; n++) {
		int16_t samples[5];
		int digits = n;
		for (int i = 0; i < 5; i++) {
			seed = 1664525u * seed + 1013904223u;
			samples[i] = n < 16807 ? edges[digits % 7] : (int16_t)(seed >> 16);
			digits /= 7;
		}
		int32_t result = filtered_adc(samples);
		qsort(samples, 5, sizeof(int16_t), compare);
		assert(result == (samples[1] + samples[2] + samples[3]) / 3);
	}
}

int main(void)
{
	test_filter();
	assert(calculate_pct_from_lookup(INT32_MIN) == 0);
#ifdef FROSTBEE_DISPLAY
	const int mv[] = {3249,3250,3262,3263,3500,3650,3700,3701,3750,3800,3900,3905,4000,4100,4101};
	const int expected[] = {0,0,0,1,10,20,40,41,70,100,140,142,170,200,200};
	for (unsigned i = 0; i < sizeof(mv) / sizeof(*mv); i++)
		assert(calculate_pct_from_lookup(mv[i]) == expected[i]);
#else
	assert(calculate_pct_from_lookup(2799) == 0);
	assert(calculate_pct_from_lookup(2800) == 0);
	assert(calculate_pct_from_lookup(2801) == 0);
	assert(calculate_pct_from_lookup(2900) == 10);
	assert(calculate_pct_from_lookup(3000) == 20);
	assert(calculate_pct_from_lookup(3100) == 40);
	assert(calculate_pct_from_lookup(3200) == 60);
	assert(calculate_pct_from_lookup(3250) == 80);
	assert(calculate_pct_from_lookup(3300) == 100);
	assert(calculate_pct_from_lookup(3325) == 120);
	assert(calculate_pct_from_lookup(3400) == 180);
	assert(calculate_pct_from_lookup(3425) == 190);
	assert(calculate_pct_from_lookup(3449) == 199);
	assert(calculate_pct_from_lookup(3450) == 200);
	assert(calculate_pct_from_lookup(3451) == 200);
	assert(calculate_pct_from_lookup(3650) == 200);
#endif
	assert(calculate_pct_from_lookup(INT32_MAX) == 200);

	int previous = 0;
	for (int mv = 0; mv <= 5000; mv++) {
		int pct = calculate_pct_from_lookup(mv);

		assert(pct >= previous && pct <= 200);
		previous = pct;
	}
}
