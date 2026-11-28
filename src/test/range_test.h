/*
 * RANGE TESTING ONLY. Not part of the mesh.
 *
 * Measures packet loss between two boards, to find the maximum range:
 * the farthest distance where loss stays at or below 1 %.
 *
 * How it counts loss without any new packet type:
 *  - Every board's own "reading" becomes its bundle number: 0, 1, 2, ...
 *    raised by one for every bundle it actually sent. It rides in the
 *    weight field of the sender's own row, which is in every bundle.
 *    (The fake weights are switched off in this build.)
 *  - The board on the laptop sees which bundle numbers arrived. A gap in
 *    the numbers is a lost bundle.
 *  - The numbers cannot show time before the first bundle that arrived,
 *    after the last one, or while the far board was quiet (it stops sending
 *    when it loses node 0). So loss is counted against whichever is more:
 *    the bundles it says it sent, or one per 160 ms frame of the stop.
 *
 * Shell, on the laptop board only (the far board needs no commands):
 *   range <distance_m> [seconds]   measure for that long (default 60 s) and
 *                                  print one CSV line per board heard
 *   range csv                      print every stop measured since boot
 *   range clear                    forget them
 *
 * Turn it off with CONFIG_RANGE_TEST=n in prj.conf. The functions below then
 * become empty and range_test.c is not built.
 */

#ifndef RANGE_TEST_H
#define RANGE_TEST_H

#include <stdbool.h>
#include <stdint.h>

#ifdef CONFIG_RANGE_TEST

/* Mesh thread, just before a bundle may be built: put our bundle number in our own row. */
void range_test_before_send(void);

/* Mesh thread, after a send. Only a bundle that really went out raises the number. */
void range_test_sent(bool ok);

/* A valid bundle (right length, valid sender) arrived. Called in the radio interrupt. */
void range_test_rx(const uint8_t *data, int8_t rssi_dbm, int64_t rx_end_us);

#else

static inline void range_test_before_send(void)
{
}

static inline void range_test_sent(bool ok)
{
}

static inline void range_test_rx(const uint8_t *data, int8_t rssi_dbm, int64_t rx_end_us)
{
}

#endif

#endif
