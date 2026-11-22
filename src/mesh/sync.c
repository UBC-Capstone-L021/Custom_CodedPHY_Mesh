/* Slot timing: deciding WHEN this node sends. The design is in sync.h. */

#include <zephyr/kernel.h>

#include "sync.h"

BUILD_ASSERT(SYNC_AIRTIME_US + SYNC_TX_LEAD_US < SYNC_SLOT_US, "a bundle must fit in one slot");

/*
 * The one number sync is about: the time at which some slot 0 began, on our
 * own clock. Every other slot 0 is a whole number of frames before or after.
 *
 * Written in the radio interrupt, read by the mesh thread. It is 64 bits, so
 * the thread must copy it with interrupts locked (see sync_next_slot_us()).
 */
static int64_t frame_start_us;

/* False until we have heard a bundle, or (node 0 only) started our own frame. */
static bool have_timing;

/* When this board booted, for node 0's listen-first rule. */
static int64_t boot_us;

int64_t sync_now_us(void)
{
	return k_ticks_to_us_floor64(k_uptime_ticks());
}

void sync_init(void)
{
	boot_us = sync_now_us();
}

void sync_on_rx(uint8_t sender_id, int64_t rx_end_us)
{
	/*
	 * TODO: work out where slot 0 began and store it.
	 *
	 * What you know:
	 *  - the bundle ended at rx_end_us
	 *  - it took SYNC_AIRTIME_US on air, so the sender's slot began that
	 *    long before
	 *  - the sender's slot is number sender_id, each slot is SYNC_SLOT_US
	 *
	 * Then set frame_start_us and have_timing. We are already in the
	 * interrupt, so no lock is needed here.
	 */
	ARG_UNUSED(sender_id);
	ARG_UNUSED(rx_end_us);
}

int64_t sync_next_slot_us(void)
{
	unsigned int key;
	int64_t start;
	bool timing;

	key = irq_lock();
	start = frame_start_us;
	timing = have_timing;
	irq_unlock(key);

	/*
	 * TODO: return the next time our slot begins.
	 *
	 * Our slot begins at start + node_id_get() * SYNC_SLOT_US, plus any
	 * whole number of frames. Pick the first one that is still in the
	 * future. Things to decide:
	 *  - Send SYNC_TX_LEAD_US early, so the first bit lands on the slot
	 *    boundary?
	 *  - Where does the slack go: start a little after the boundary so a
	 *    slightly late neighbour does not get stepped on?
	 *  - What to return while timing is false. Node 0 has to start a frame
	 *    of its own at some point: set frame_start_us and have_timing here
	 *    (with the lock) once its boot listen is over.
	 *
	 * Placeholder: wake up once per frame, with no relation to anyone else.
	 */
	ARG_UNUSED(start);
	ARG_UNUSED(timing);

	return sync_now_us() + SYNC_FRAME_US;
}

bool sync_may_send(void)
{
	/*
	 * TODO: the rules for who may send.
	 *
	 *  - No timing yet: nobody sends.
	 *  - Node 0: always, except during its boot listen
	 *    (SYNC_BOOT_LISTEN_FRAMES frames after boot_us).
	 *  - Everyone else: only while the row for node 0 is fresh. Use
	 *    mesh_get(0, &row, &age_ms): it must return true and age_ms must be
	 *    under SYNC_QUIET_MS.
	 *
	 * Placeholder: always send, as before.
	 */
	ARG_UNUSED(boot_us);

	return true;
}
