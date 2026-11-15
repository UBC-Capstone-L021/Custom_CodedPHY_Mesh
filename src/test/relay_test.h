/*
 * RELAY TESTING ONLY. Not part of the mesh.
 *
 * Tools for proving on a desk that data really travels through a relay:
 *  - block <id> / unblock <id>: pretend a node is out of range
 *  - a "via" column in `show`: which board each row was last learned from
 *  - an "rssi" column in `show`: signal strength of the last packet heard
 *    from that node's own radio (blocked packets do not count)
 *
 * Turn all of it off with CONFIG_RELAY_TEST=n in prj.conf. The functions
 * below then become empty and relay_test.c is not built.
 */

#ifndef RELAY_TEST_H
#define RELAY_TEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef CONFIG_RELAY_TEST

/* A packet arrived. Returns true if its sender is blocked and it must be dropped. */
bool relay_test_rx(const uint8_t *data, uint8_t len, int8_t rssi_dbm);

/* Node id's row was just taken from a bundle sent by sender_id. */
void relay_test_learned(uint8_t id, uint8_t sender_id);

/* Text for the "via" column: "direct", a relay's ID, or "-" if not learned. */
void relay_test_via_str(uint8_t id, char *out, size_t out_len);

/* Text for the "rssi" column: dBm of the last packet heard from id, or "-". */
void relay_test_rssi_str(uint8_t id, char *out, size_t out_len);

#else

static inline bool relay_test_rx(const uint8_t *data, uint8_t len, int8_t rssi_dbm)
{
	return false;
}

static inline void relay_test_learned(uint8_t id, uint8_t sender_id)
{
}

static inline void relay_test_via_str(uint8_t id, char *out, size_t out_len)
{
}

static inline void relay_test_rssi_str(uint8_t id, char *out, size_t out_len)
{
}

#endif

#endif
