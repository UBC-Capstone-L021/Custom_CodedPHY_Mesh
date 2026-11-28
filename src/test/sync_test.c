/*
 * SYNC TESTING ONLY. Not part of the mesh. See sync_test.h.
 * Built only when CONFIG_SYNC_TEST=y.
 */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

#include "node_id.h"
#include "sync.h"
#include "sync_test.h"

#define MEASURE_S 5

/* What a node sending once per frame should give us in the measuring time. */
#define EXPECTED_BUNDLES ((int)(MEASURE_S * 1000000LL / SYNC_FRAME_US))

/* ---- counters, all since boot ------------------------------------------- */

struct counts
{
	uint32_t heard[NODE_MAX_NODES];	   /* Bundles straight from that node */
	uint32_t readings[NODE_MAX_NODES]; /* New readings stored, by any route */
	uint32_t missed[NODE_MAX_NODES];   /* Readings skipped (counter gaps) */
	uint32_t sent;
	uint32_t send_failed;
};

/* Written in the radio interrupt and the mesh thread, copied by the shell. */
static struct counts live;

/* ---- timing error, restarted by every `rx` ------------------------------ */

struct timing
{
	uint32_t samples;
	int32_t min_us;
	int32_t max_us;
	int64_t sum_us;
};

static struct timing timing[NODE_MAX_NODES];

/* ---- hooks -------------------------------------------------------------- */

void sync_test_heard(uint8_t sender_id)
{
	live.heard[sender_id]++;
}

void sync_test_reading(uint8_t id, bool was_known, uint8_t old_counter, uint8_t new_counter)
{
	uint8_t step = new_counter - old_counter; // Wraps, so 255 -> 0 is a step of 1

	live.readings[id]++;

	// A step of 1 is the next reading. 2 to 127 means some were skipped.
	// Anything else is a first sighting or a reboot, not a loss.
	if (was_known && step >= 2 && step <= 127)
	{
		live.missed[id] += step - 1;
	}
}

void sync_test_sent(bool ok)
{
	// Called from the mesh thread, so lock out the interrupt for the update
	unsigned int key = irq_lock();

	if (ok)
	{
		live.sent++;
	}
	else
	{
		live.send_failed++;
	}

	irq_unlock(key);
}

void sync_test_timing(uint8_t sender_id, int32_t error_us)
{
	struct timing *t = &timing[sender_id];

	if (t->samples == 0 || error_us < t->min_us)
	{
		t->min_us = error_us;
	}
	if (t->samples == 0 || error_us > t->max_us)
	{
		t->max_us = error_us;
	}

	t->sum_us += error_us;
	t->samples++;
}

/* ---- shell command ------------------------------------------------------ */

static int cmd_rx(const struct shell *sh, size_t argc, char **argv)
{
	static struct counts before;
	static struct counts after;
	static struct timing measured[NODE_MAX_NODES];
	unsigned int key;

	// Start: remember the counters and restart the timing measurement
	key = irq_lock();
	before = live;
	memset(timing, 0, sizeof(timing));
	irq_unlock(key);

	shell_print(sh, "Measuring for %d s...", MEASURE_S);
	k_sleep(K_SECONDS(MEASURE_S));

	key = irq_lock();
	after = live;
	memcpy(measured, timing, sizeof(measured));
	irq_unlock(key);

	shell_print(sh, "Sent %u, failed %u. A node sending every frame gives %d bundles.",
				(unsigned int)(after.sent - before.sent),
				(unsigned int)(after.send_failed - before.send_failed), EXPECTED_BUNDLES);
	shell_print(sh, " id  heard  readings  missed  timing error us (min / mean / max)");

	for (uint8_t id = 0; id < NODE_MAX_NODES; id++)
	{
		// Skip nodes we have never had anything from
		if (after.heard[id] == 0 && after.readings[id] == 0)
		{
			continue;
		}

		shell_fprintf(sh, SHELL_NORMAL, "%3u  %5u  %8u  %6u  ", id,
					  (unsigned int)(after.heard[id] - before.heard[id]),
					  (unsigned int)(after.readings[id] - before.readings[id]),
					  (unsigned int)(after.missed[id] - before.missed[id]));

		if (measured[id].samples == 0)
		{
			shell_fprintf(sh, SHELL_NORMAL, "not measured\n");
		}
		else
		{
			int mean_us = (int)(measured[id].sum_us / (int64_t)measured[id].samples);

			shell_fprintf(sh, SHELL_NORMAL, "%d / %d / %d\n", (int)measured[id].min_us,
						  mean_us, (int)measured[id].max_us);
		}
	}

	shell_print(sh, "");
	shell_print(sh, "Since boot: sent %u, failed %u", (unsigned int)after.sent,
				(unsigned int)after.send_failed);
	shell_print(sh, " id  heard  readings  missed");

	for (uint8_t id = 0; id < NODE_MAX_NODES; id++)
	{
		if (after.heard[id] == 0 && after.readings[id] == 0)
		{
			continue;
		}

		shell_print(sh, "%3u  %5u  %8u  %6u", id, (unsigned int)after.heard[id],
					(unsigned int)after.readings[id], (unsigned int)after.missed[id]);
	}

	return 0;
}

SHELL_CMD_REGISTER(rx, NULL, "Sync test: count what this board receives for 5 s", cmd_rx);
