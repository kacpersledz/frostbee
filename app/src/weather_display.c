// SPDX-License-Identifier: MIT
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(weather_display, LOG_LEVEL_INF);
#include "weather_render.h"

K_MSGQ_DEFINE(readings, sizeof(struct weather), 1, 1);

void display_submit(struct weather values)
{
	/* A slow panel only needs the most recent complete snapshot. */
	if (k_msgq_put(&readings, &values, K_NO_WAIT) != 0) {
		k_msgq_purge(&readings);
		(void)k_msgq_put(&readings, &values, K_NO_WAIT);
	}
}

void display_run(void)
{
	static struct weather values;
	static struct display_state state = {0};

	for (;;) {
		if (k_msgq_get(&readings, &values, K_FOREVER) == 0) {
			int rc = display_update(&state, values);

			if (rc < 0) {
				LOG_WRN("Panel update failed: %d", rc);
			}
		}
	}
}
