/*
 * RADIO TIMING TESTING ONLY. Not part of the mesh.
 *
 * Measures how long one send takes, from the moment the mesh thread starts
 * building a bundle until radio_send() returns and the radio is back in
 * receive mode. That is the time this node cannot hear anyone.
 *
 * It measures from outside radio_send(), so it keeps working whatever
 * changes inside radio.c.
 *
 * The `txtime` shell command measures for 5 s and prints min / mean / max,
 * compared with the expected air time (SYNC_AIRTIME_US) and the slot length
 * (SYNC_SLOT_US).
 *
 * Turn it off with CONFIG_RADIO_TIMING_TEST=n in prj.conf. The function below
 * then becomes empty and radio_timing_test.c is not built.
 */

#ifndef RADIO_TIMING_TEST_H
#define RADIO_TIMING_TEST_H

#include <stdint.h>

#ifdef CONFIG_RADIO_TIMING_TEST

/* One successful send took send_time_us. Called from the mesh thread. */
void radio_timing_test_send(int64_t send_time_us);

#else

static inline void radio_timing_test_send(int64_t send_time_us)
{
}

#endif

#endif
