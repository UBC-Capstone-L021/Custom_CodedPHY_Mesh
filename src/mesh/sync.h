/*
 * Slot timing: deciding WHEN this node sends.
 *
 * The design:
 *  - Time is cut into frames of NODE_MAX_NODES slots. A node sends in the
 *    slot equal to its ID, once per frame.
 *  - Any bundle we hear tells us where the frame is, because it carries the
 *    sender's ID and we know how long a bundle takes on air.
 *  - Node 0 (dedicated receiver) always sends. Every other node sends only while
 *    its row for node 0 is fresher than SYNC_QUIET_MS. Otherwise it listens.
 *  - At boot, node 0 listens for SYNC_BOOT_LISTEN_FRAMES first and joins an
 *    existing mesh if it hears one.
 *
 * We never change the clock. We only keep one number, "where slot 0 begins
 * on my own clock", and move that.
 *
 * All times are microseconds since boot (see sync_now_us()).
 */

#ifndef SYNC_H
#define SYNC_H

#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

/* ---- Tunable parameters---- */

#define SYNC_SLOT_US (10 * 1000)
#define SYNC_FRAME_US ((int64_t)NODE_MAX_NODES * SYNC_SLOT_US)

/*
 * Time one bundle spends on air at 125 kbps, where every bit takes 8 us:
 * For 106 bytes this is 7440 us.
 */
#define SYNC_AIRTIME_US (80 + 256 + 16 + 24 + (1 + MESH_BUNDLE_LEN + 3) * 64 + 24)

/*
 * TX overhead measured in radio_send()
 */
#define SYNC_TX_OVERHEAD_US 100

/*
 * The radio is switched on or off for a slot this long before the slot
 * starts: halfway through the gap between the previous slot's bundle and this
 * one, so a slightly early or late bundle is never cut. About 1.2 ms.
 */
#define SYNC_LISTEN_EARLY_US ((SYNC_SLOT_US - SYNC_AIRTIME_US - SYNC_TX_OVERHEAD_US) / 2)

/* Stop sending when node 0's row has not changed for this long. */
#define SYNC_QUIET_MS (2 * MESH_STALE_MS)

/* Node 0 only: how long to listen at boot before starting its own frame. */
#define SYNC_BOOT_LISTEN_FRAMES 3

/* ---- Interface ---- */

void sync_init(void);

/* The current time in microseconds since boot. Safe in an interrupt. */
int64_t sync_now_us(void);

/*
 * A valid bundle from sender_id finished arriving at rx_end_us.
 * Called from the radio interrupt: keep it short, no printing.
 */
void sync_on_rx(uint8_t sender_id, int64_t rx_end_us);

/*
 * The first slot (of any node) that begins after after_us: when it begins and
 * whose slot it is. Returns false while we have no timing yet.
 * Node 0 starts its own frame here once its boot listen is over.
 */
bool sync_next_slot(int64_t after_us, int64_t *start_us, uint8_t *slot);

/* Is this node allowed to send right now? Called just before each send. */
bool sync_may_send(void);

#endif
