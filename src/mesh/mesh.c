/* Mesh layer: the per-node table and the bundles that spread it. */

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "mesh.h"
#include "radio.h"
#include "sync.h"

#include "relay_test.h"
#include "sync_test.h"
#include "radio_timing_test.h"

BUILD_ASSERT(MESH_BUNDLE_LEN <= RADIO_MAX_PAYLOAD);
BUILD_ASSERT(NODE_MAX_NODES <= 16, "the bundle bitmap is 2 bytes");

struct entry
{
	bool known;			 /* False until we hold a real reading for this node. */
	struct mesh_row row; /* The actual node data  */
	uint32_t changed_ms; /* Our own uptime when the row last changed. Never sent. */
};

/* table[n] is what this board currently believes about node n. */
static struct entry table[NODE_MAX_NODES];

/* Put a row in the table and restart its stale timer. */
static void row_store(uint8_t id, const struct mesh_row *row)
{
	table[id].row = *row;
	table[id].known = true;
	table[id].changed_ms = k_uptime_get_32();
}

/* Put id's entire row from table into the bundle */
static void bundle_body_add(uint8_t id, uint8_t *buf)
{
	uint16_t index = MESH_BUNDLE_HEADER_LEN + (id * MESH_ROW_LEN);

	// All 7 bytes for this node id

	buf[index] = table[id].row.counter;
	buf[index + 1] = table[id].row.weight0;
	buf[index + 2] = table[id].row.weight1;
	buf[index + 3] = table[id].row.weight2;
	buf[index + 4] = table[id].row.weight3;
	buf[index + 5] = table[id].row.battery_pct;
	buf[index + 6] = table[id].row.ack;
}

/* Read id's entire row out of a received bundle */
static void bundle_body_get(uint8_t id, const uint8_t *buf, struct mesh_row *row)
{
	uint16_t index = MESH_BUNDLE_HEADER_LEN + (id * MESH_ROW_LEN);

	// All 7 bytes for this node id

	row->counter = buf[index];
	row->weight0 = buf[index + 1];
	row->weight1 = buf[index + 2];
	row->weight2 = buf[index + 3];
	row->weight3 = buf[index + 4];
	row->battery_pct = buf[index + 5];
	row->ack = buf[index + 6];
}

/* Should a received row replace the one we hold for node id? */
static bool row_is_newer(uint8_t id, const struct mesh_row *incoming)
{
	if (!table[id].known)
	{
		return true; // First time we hear about this node
	}

	// The subtraction wraps, so 2 counts as newer than 250 (2 - 250 = 8)
	if ((int8_t)(incoming->counter - table[id].row.counter) > 0)
	{
		return true;
	}

	// Our row went stale and the counter differs: the node rebooted and restarted at 0
	return incoming->counter != table[id].row.counter &&
		   k_uptime_get_32() - table[id].changed_ms > MESH_STALE_MS;
}

/*
 * Table to bytes. Filling buf (MESH_BUNDLE_LEN bytes) using the layout in mesh.h
 * and return the number of bytes to send. Returning 0 sends nothing.
 * Designed this way so it's easier to change bundle handling if needed.
 */
static uint8_t bundle_build(uint8_t *buf)
{
	uint16_t known_node_bm = 0;
	for (int i = 0; i < NODE_MAX_NODES; ++i)
	{
		if (table[i].known)
		{
			known_node_bm |= (uint16_t)(1u) << i; // Setting known node bitmap
			bundle_body_add(i, buf);			  // Bundle body
		}
	}

	// Bundle header
	buf[0] = node_id_get();		 // byte 0 is sender ID
	buf[1] = known_node_bm;		 // byte 1 is bit map [7:0]
	buf[2] = known_node_bm >> 8; // byte 2 is bit map [15:8]

	return MESH_BUNDLE_LEN;
}

/*
 * Bytes -> table. Called for every packet that passed the CRC.
 *
 * For each row the bitmap marks as real, decide whether it is newer than the
 * one in the table and, if so, call row_store().
 *
 * Things being handled:
 *  - A packet with the wrong length, or a sender ID that is out of range
 *  - Our own row: nobody else may overwrite it
 *  - The counter wrapping from 255 back to 0
 *  - A node that rebooted and restarted its counter at 0
 */
static void bundle_merge(const uint8_t *buf, uint8_t len)
{
	// No printing here: this runs inside the radio interrupt
	if (len != MESH_BUNDLE_LEN)
	{
		return;
	}

	uint8_t id = node_id_get();
	uint8_t sender_id = buf[0];

	if (sender_id >= NODE_MAX_NODES)
	{
		return;
	}

	uint16_t known_node_bm = (uint16_t)buf[2] << 8 | (uint16_t)buf[1];

	for (int i = 0; i < NODE_MAX_NODES; ++i)
	{
		struct mesh_row incoming;

		// Skip our own row and rows the sender does not have
		if (id == i || !(known_node_bm & (uint16_t)(1u) << i))
		{
			continue;
		}

		bundle_body_get(i, buf, &incoming);

		if (row_is_newer(i, &incoming))
		{
			/* Sync testing : must see the old row before it is replaced */
			sync_test_reading(i, table[i].known, table[i].row.counter, incoming.counter);

			row_store(i, &incoming); // Also sets known and restarts the stale timer

			/* Relay testing  */
			relay_test_learned(i, sender_id);
		}
	}
}

/* ------------------------------------------------------------------------- */

static void on_rx(const uint8_t *data, uint8_t len, int8_t rssi_dbm)
{
	// Taken first, so it is as close as possible to the end of the packet
	int64_t rx_end_us = sync_now_us();

	/* Relay testing: drop packets from a blocked sender */
	if (relay_test_rx(data, len, rssi_dbm))
	{
		return;
	}

	// Only a real bundle from a valid sender may set our timing
	if (len == MESH_BUNDLE_LEN && data[0] < NODE_MAX_NODES)
	{
		sync_on_rx(data[0], rx_end_us);

		/* Sync testing */
		sync_test_heard(data[0]);
	}

	/* Already in the radio interrupt, so nothing else touches the table. */
	bundle_merge(data, len);
}

void mesh_set_own_reading(int32_t weight_g, uint8_t battery_pct)
{
	uint8_t id = node_id_get();
	unsigned int key;

	if (id >= NODE_MAX_NODES)
	{
		return;
	}

	key = irq_lock();
	table[id].row.counter++;
	table[id].row.weight0 = weight_g;
	table[id].row.weight1 = weight_g >> 8;
	table[id].row.weight2 = weight_g >> 16;
	table[id].row.weight3 = weight_g >> 24;
	table[id].row.battery_pct = battery_pct;
	table[id].known = true;
	table[id].changed_ms = k_uptime_get_32();
	irq_unlock(key);
}

bool mesh_get(uint8_t id, struct mesh_row *row, uint32_t *age_ms)
{
	unsigned int key;
	bool known;

	if (id >= NODE_MAX_NODES)
	{
		return false;
	}

	key = irq_lock();
	known = table[id].known;
	*row = table[id].row;
	*age_ms = k_uptime_get_32() - table[id].changed_ms;
	irq_unlock(key);

	return known;
}

static K_THREAD_STACK_DEFINE(mesh_stack, 1024);
static struct k_thread mesh_thread;

static void mesh_thread_fn(void *p1, void *p2, void *p3)
{
	static uint8_t buf[MESH_BUNDLE_LEN];
	unsigned int key;
	uint8_t len;

	while (1)
	{
		uint8_t id = node_id_get();

		if (id >= NODE_MAX_NODES)
		{
			/* No ID yet: listen */
			k_sleep(K_SECONDS(1));
			continue;
		}

		/* Sleep until our slot. sync.c decides when that is. */
		k_sleep(K_TIMEOUT_ABS_US(sync_next_slot_us()));

		if (!sync_may_send())
		{
			continue; /* Quiet for now: keep listening, try again next frame. */
		}

		uint32_t send_start_us = k_cycle_get_32();

		key = irq_lock();
		len = bundle_build(buf);
		irq_unlock(key);

		if (len == MESH_BUNDLE_LEN)
		{
			int err = radio_send(buf, len);

			/* Radio timing testing  */
			if (!err)
			{
				uint32_t send_end_us = k_cycle_get_32();
				int64_t send_time_us = send_end_us - send_start_us;

				radio_timing_test_send(send_time_us);
			}

			/* Sync testing  */
			sync_test_sent(err == 0);
		}
	}
}

int mesh_init(void)
{
	int err;

	sync_init(); /* Before the radio starts, so the first packet finds it ready. */

	err = radio_init(on_rx);

	if (err)
	{
		return err;
	}

	k_thread_create(&mesh_thread, mesh_stack, K_THREAD_STACK_SIZEOF(mesh_stack),
					mesh_thread_fn, NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);

	return 0;
}
