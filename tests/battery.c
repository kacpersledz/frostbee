#include <assert.h>
#include "battery.h"

int main(void)
{
	assert(calculate_pct_from_lookup(INT32_MIN) == 0);
	assert(calculate_pct_from_lookup(2799) == 0);
	assert(calculate_pct_from_lookup(2800) == 0);
	assert(calculate_pct_from_lookup(3050) == 27);
	assert(calculate_pct_from_lookup(3300) == 90);
	assert(calculate_pct_from_lookup(3325) == 105);
	assert(calculate_pct_from_lookup(3650) == 200);
	assert(calculate_pct_from_lookup(3651) == 200);
	assert(calculate_pct_from_lookup(INT32_MAX) == 200);

	int previous = 0;
	for (int mv = 0; mv <= 5000; mv++) {
		int pct = calculate_pct_from_lookup(mv);

		assert(pct >= previous && pct <= 200);
		previous = pct;
	}
}
