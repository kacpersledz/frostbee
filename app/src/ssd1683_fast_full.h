// SPDX-License-Identifier: MIT
// Included only by the standalone WD_2 fast full diagnostic.
_Static_assert(sizeof(frame) == 15000, "SSD1683 full RAM plane");

static unsigned current_test;
static uint32_t started;

static int show(unsigned test, const char *expected, enum pattern pattern, bool fast, bool init)
{
	LOG_INF("T%u %s expected %s on white", test, fast ? "FAST" : "F7", expected);
	current_test = test;
	started = k_uptime_get_32();
	if (init)
		TRY(init_panel());
	TRY(plane(0x24, pattern, false));
	TRY(plane(0x26, NO_RED, false));
	if (fast) {
		// GxEPD2 GDEY042Z98 _Update_Full, SSD1683 rev 1 pp. 27-29.
		LOG_INF("1a=5a00 temperature override, load OTP waveform");
		WRITE(0x1a, 0x5a, 0);
		TRY(activate(0x91, false));
		k_msleep(2);
	}
	TRY(activate(fast ? 0xc7 : 0xf7, true));
	LOG_INF("T%u refresh total=%u ms, inspect visually for 15 s", test,
		k_uptime_get_32() - started);
	k_sleep(K_SECONDS(15));
	return 0;
}

static int cycle(unsigned test)
{
	current_test = test;
	started = k_uptime_get_32();
	LOG_INF("T%u sleep cycle", test);
	TRY(deep_sleep());
	LOG_INF("T%u wake and reinitialize", test);
	return init_panel();
}

static int sequence(void)
{
	TRY(show(1, "LEFT", LEFT, false, true));
	TRY(show(2, "RIGHT", RIGHT, true, false));
	TRY(show(3, "CENTER", CENTER, true, false));
	TRY(show(4, "blank", WHITE, true, false));
	TRY(cycle(5));
	TRY(show(6, "LEFT", LEFT, true, false));
	TRY(cycle(7));
	return show(7, "RIGHT", RIGHT, true, false);
}

static int refresh(panel_source render, const void *context, const void *previous,
		   panel_source header, unsigned scan_width)
{
	ARG_UNUSED(reset_panel);
	ARG_UNUSED(operate);
	LOG_INF("FAST FULL only, black 96x120. BUSY cannot verify rendering");
	int result = sequence();
	if (result)
		LOG_ERR("T%u failed rc=%d elapsed=%u ms", current_test, result, k_uptime_get_32() - started);
	// Reset for an independent standard recovery with internal temperature.
	int recovery = show(8, "blank", WHITE, false, true);
	if (recovery) {
		LOG_ERR("T8 recovery failed rc=%d elapsed=%u ms, fallback reset", recovery,
			k_uptime_get_32() - started);
		int reset_rc = reset_panel();
		LOG_INF("fallback reset rc=%d", reset_rc);
	}
	LOG_INF("T9 final deep sleep");
	int sleep_rc = deep_sleep();
	LOG_INF("T9 sleep rc=%d", sleep_rc);
	return result ? result : recovery ? recovery : sleep_rc;
}
