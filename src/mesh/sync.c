/* Slot timing: deciding WHEN this node sends. The design is in sync.h. */

#include <zephyr/kernel.h>

#include "sync.h"
#include "node_id.h"

BUILD_ASSERT(SYNC_AIRTIME_US + SYNC_TX_OVERHEAD_US < SYNC_SLOT_US, "a bundle must fit in one slot");

/*
 * The one number sync is about: the time at which some slot 0 began, on our
 * own clock. Every other slot 0 is a whole number of frames before or after.
 *
 * Written in the radio interrupt, read by the mesh thread. It is 64 bits, so
 * the thread must copy it with interrupts locked.
 */
static int64_t frame_start_us;

/* False until we have heard a bundle, or (node 0 only) started our own frame. */
static bool have_timing;

/* When this board booted, for node 0's listen-first rule. */
static int64_t boot_us;

int64_t sync_now_us(void)
{
	return k_cyc_to_us_floor64(k_cycle_get_64());
}

void sync_init(void)
{
	boot_us = sync_now_us();
	have_timing = 0;
}

/* The frame_start is a guesstimate of when node_0 started TX */
void sync_on_rx(uint8_t sender_id, int64_t rx_end_us)
{
	frame_start_us = rx_end_us - (SYNC_AIRTIME_US + SYNC_TX_OVERHEAD_US + sender_id * SYNC_SLOT_US);
	have_timing = 1;
}

/* Division that rounds down, also for negative a (C rounds toward 0). */
static int64_t floor_div(int64_t a, int64_t b)
{
	int64_t q = a / b;

	return (a % b < 0) ? q - 1 : q;
}

bool sync_next_slot(int64_t after_us, int64_t *start_us, uint8_t *slot)
{
	unsigned int key;
	int64_t start;
	bool timing;

	key = irq_lock();
	start = frame_start_us;
	timing = have_timing;
	irq_unlock(key);

	if (!timing)
	{
		int64_t now = sync_now_us();

		/* Node 0: listens for SYNC_BOOT_LISTEN_FRAMES, then starts its own frame. */
		if (node_id_get() != 0 || now < boot_us + SYNC_BOOT_LISTEN_FRAMES * SYNC_FRAME_US)
		{
			return false;
		}

		key = irq_lock();
		frame_start_us = now; // Slot 0 starts now
		have_timing = 1;
		irq_unlock(key);

		start = now;
	}

	/* Slots are counted from a slot 0 that may lie in the past or the future. */
	int64_t n = floor_div(after_us - start, SYNC_SLOT_US) + 1;
	int64_t s = n % NODE_MAX_NODES;

	*start_us = start + n * SYNC_SLOT_US;
	*slot = (uint8_t)(s < 0 ? s + NODE_MAX_NODES : s);

	return true;
}

bool sync_may_send(void)
{

	unsigned int key;
	bool timing;

	key = irq_lock();
	timing = have_timing;
	irq_unlock(key);

	struct mesh_row row;
	uint32_t age_ms;

	/* Node 0 gets timing when its boot listen ends; its own row 0 is always fresh. */
	if (timing
		&& mesh_get(0, &row, &age_ms)
		&& age_ms < SYNC_QUIET_MS)
	{
		return true;
	}

	return false;
}
