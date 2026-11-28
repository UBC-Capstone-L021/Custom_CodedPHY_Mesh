/*
 * RADIO TIMING TESTING ONLY. Not part of the mesh. See radio_timing_test.h.
 * Built only when CONFIG_RADIO_TIMING_TEST=y.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

#include "radio_timing_test.h"
#include "sync.h"

#define MEASURE_S 5

/* One send per 160 ms frame gives about 31 in 5 s. Room for twice that. */
#define MAX_SAMPLES 64

/* How many send times to print on one line. */
#define PER_LINE 8

struct send_log
{
	uint32_t count;				/* Sends recorded in times[] */
	uint32_t dropped;			/* Sends that did not fit in times[] */
	int32_t times[MAX_SAMPLES]; /* Send times in us, in the order they happened */
};

/* Written by the mesh thread, copied and restarted by the shell thread. */
static struct send_log log;

void radio_timing_test_send(int64_t send_time_us)
{
	unsigned int key = irq_lock();

	if (log.count < MAX_SAMPLES)
	{
		log.times[log.count] = (int32_t)send_time_us;
		log.count++;
	}
	else
	{
		log.dropped++;
	}

	irq_unlock(key);
}

static int cmd_txtime(const struct shell *sh, size_t argc, char **argv)
{
	static struct send_log result; // Static: too big for the shell's stack
	unsigned int key;
	int32_t min_us;
	int32_t max_us;
	int64_t sum_us = 0;

	// Start a fresh measurement
	key = irq_lock();
	memset(&log, 0, sizeof(log));
	irq_unlock(key);

	shell_print(sh, "Measuring sends for %d s...", MEASURE_S);
	k_sleep(K_SECONDS(MEASURE_S));

	key = irq_lock();
	result = log;
	irq_unlock(key);

	if (result.count == 0)
	{
		shell_print(sh, "No successful sends. Is the ID set, and is this node allowed to send?");
		return 0;
	}

	// Every send time, in order
	shell_print(sh, "Send times in us, in order (%u sends):", (unsigned int)result.count);

	min_us = result.times[0];
	max_us = result.times[0];

	for (uint32_t i = 0; i < result.count; i++)
	{
		int32_t t = result.times[i];

		shell_fprintf(sh, SHELL_NORMAL, "%6d", (int)t);
		if ((i + 1) % PER_LINE == 0 || i + 1 == result.count)
		{
			shell_fprintf(sh, SHELL_NORMAL, "\n");
		}

		if (t < min_us)
		{
			min_us = t;
		}
		if (t > max_us)
		{
			max_us = t;
		}
		sum_us += t;
	}

	if (result.dropped > 0)
	{
		shell_print(sh, "(%u more sends did not fit in the list)", (unsigned int)result.dropped);
	}

	// Summary of the list above
	int mean_us = (int)(sum_us / (int64_t)result.count);

	shell_print(sh, "");
	shell_print(sh, "Min / mean / max us:  %d / %d / %d", (int)min_us, mean_us, (int)max_us);
	shell_print(sh, "Air time us:          %d (SYNC_AIRTIME_US, calculated)", SYNC_AIRTIME_US);
	shell_print(sh, "Overhead us:          %d / %d / %d (send time minus air time)",
				(int)min_us - SYNC_AIRTIME_US, mean_us - SYNC_AIRTIME_US,
				(int)max_us - SYNC_AIRTIME_US);
	shell_print(sh, "Slot us:              %d, spare after the slowest send: %d", SYNC_SLOT_US,
				SYNC_SLOT_US - (int)max_us);

	if (max_us > SYNC_SLOT_US)
	{
		shell_print(sh, "FAIL: a send took longer than one slot");
	}
	else
	{
		shell_print(sh, "PASS: every send fits in one slot");
	}

	return 0;
}

SHELL_CMD_REGISTER(txtime, NULL, "Radio timing test: list how long each send takes for 5 s",
				   cmd_txtime);
