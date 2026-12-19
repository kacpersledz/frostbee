/* SPDX-License-Identifier: MIT */
#include <zephyr/init.h>
#include <nrfx.h>
#include "watchdog.h"

#define LF_TICKS 32768U

void watchdog_feed(void)
{
	NRF_WDT->RR[0] = WDT_RR_RR_Reload;
}

static int watchdog_start(void)
{
	if (!NRF_WDT->RUNSTATUS) {
		NRF_WDT->CONFIG = WDT_CONFIG_SLEEP_Msk;
		NRF_WDT->CRV = 120U * LF_TICKS - 1;
		NRF_WDT->RREN = WDT_RREN_RR0_Msk;
		NRF_WDT->TASKS_START = 1;
	} else {
		/* Locked until reset. Never confirm under an incompatible watchdog. */
		if (NRF_WDT->RREN != WDT_RREN_RR0_Msk ||
		    !(NRF_WDT->CONFIG & WDT_CONFIG_SLEEP_Msk) ||
		    NRF_WDT->CRV < 70U * LF_TICKS) {
			NVIC_SystemReset();
		}
		watchdog_feed();
	}
	return 0;
}

SYS_INIT(watchdog_start, PRE_KERNEL_1, 0);
