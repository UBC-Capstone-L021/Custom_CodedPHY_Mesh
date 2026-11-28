/*
 * SYNC TESTING ONLY. Not part of the mesh.
 *
 * Counts what this board actually received, so collisions and lost readings
 * show up as numbers. The `rx` shell command measures for 5 s and prints:
 *  - bundles heard straight from each node's own radio
 *  - readings that arrived for each node by any route, and how many were
 *    skipped (seen as gaps in that node's counter)
 *  - how many bundles this board sent, and how many sends failed
 *  - timing error per node, once you feed it (see sync_test_timing below)
 *
 * A board can only count what it received itself, so run `rx` on each board.
 *
 * Turn it off with CONFIG_SYNC_TEST=n in prj.conf. The functions below then
 * become empty and sync_test.c is not built.
 */

#ifndef SYNC_TEST_H
#define SYNC_TEST_H

#include <stdbool.h>
#include <stdint.h>

#ifdef CONFIG_SYNC_TEST

/* A valid bundle arrived from sender_id. Called in the radio interrupt. */
void sync_test_heard(uint8_t sender_id);

/*
 * A newer row for node id is about to be stored. was_known and old_counter
 * describe the row being replaced. Called in the radio interrupt.
 */
void sync_test_reading(uint8_t id, bool was_known, uint8_t old_counter, uint8_t new_counter);

/* We tried to send a bundle. ok is false if the radio reported an error. */
void sync_test_sent(bool ok);

/*
 * YOURS TO CALL. Nothing calls this yet, so `rx` prints "not measured".
 *
 * error_us is how far a bundle from sender_id landed from where OUR frame
 * expected that sender's slot: positive means late, negative means early.
 * Work it out in sync_on_rx() BEFORE you update frame_start_us, otherwise it
 * is always zero. Safe to call in the radio interrupt.
 */
void sync_test_timing(uint8_t sender_id, int32_t error_us);

#else

static inline void sync_test_heard(uint8_t sender_id)
{
}

static inline void sync_test_reading(uint8_t id, bool was_known, uint8_t old_counter,
									 uint8_t new_counter)
{
}

static inline void sync_test_sent(bool ok)
{
}

static inline void sync_test_timing(uint8_t sender_id, int32_t error_us)
{
}

#endif

#endif
