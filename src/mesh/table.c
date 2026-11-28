/* Table layer: the per-node table and the bundle bytes that carry it. */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "mesh.h"
#include "table.h"
#include "radio.h"

#include "relay_test.h"
#include "sync_test.h"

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

/* The command row this board holds. All zero means status EMPTY: none held yet. */
static struct mesh_cmd cmd;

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

	// All 6 bytes for this node id

	buf[index] = table[id].row.counter;
	buf[index + 1] = table[id].row.weight0;
	buf[index + 2] = table[id].row.weight1;
	buf[index + 3] = table[id].row.weight2;
	buf[index + 4] = table[id].row.weight3;
	buf[index + 5] = table[id].row.battery_pct;
}

/* Read id's entire row out of a received bundle */
static void bundle_body_get(uint8_t id, const uint8_t *buf, struct mesh_row *row)
{
	uint16_t index = MESH_BUNDLE_HEADER_LEN + (id * MESH_ROW_LEN);

	// All 6 bytes for this node id

	row->counter = buf[index];
	row->weight0 = buf[index + 1];
	row->weight1 = buf[index + 2];
	row->weight2 = buf[index + 3];
	row->weight3 = buf[index + 4];
	row->battery_pct = buf[index + 5];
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
 * Should a received command row replace the one we hold?
 *  - A higher counter is a newer command from node 0.
 *  - The same counter with a finished status is the target's answer coming
 *    back. A finished status never goes back to PENDING.
 */
static bool cmd_is_newer(const struct mesh_cmd *incoming)
{
	uint8_t in_status = MESH_CMD_STATUS(incoming->type_status);
	uint8_t our_status = MESH_CMD_STATUS(cmd.type_status);

	// The sender holds no command, or sent a status we do not know
	if (in_status == MESH_CMD_EMPTY || in_status > MESH_CMD_FAILED)
	{
		return false;
	}

	if (our_status == MESH_CMD_EMPTY)
	{
		return true; // First command row we hear
	}

	// Wraps like the row counters, so 2 counts as newer than 250
	int8_t diff = (int8_t)(incoming->counter - cmd.counter);

	if (diff > 0)
	{
		return true;
	}

	return diff == 0 && our_status == MESH_CMD_PENDING && in_status != MESH_CMD_PENDING;
}

/*
 * Table to bytes. Filling buf (MESH_BUNDLE_LEN bytes) using the layout in mesh.h
 * and return the number of bytes to send. Returning 0 sends nothing.
 * Designed this way so it's easier to change bundle handling if needed.
 */
uint8_t bundle_build(uint8_t *buf)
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

	// Command row, always sent. The struct is laid out exactly as on air.
	memcpy(&buf[MESH_CMD_OFFSET], &cmd, MESH_CMD_LEN);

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
 *  - The command row, with its own rule (cmd_is_newer)
 */
void bundle_merge(const uint8_t *buf, uint8_t len)
{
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

	struct mesh_cmd incoming_cmd;

	memcpy(&incoming_cmd, &buf[MESH_CMD_OFFSET], MESH_CMD_LEN);

	if (cmd_is_newer(&incoming_cmd))
	{
		cmd = incoming_cmd;
	}
}

bool cmd_take_pending(struct mesh_cmd *out)
{
	uint8_t id = node_id_get();
	unsigned int key;

	key = irq_lock();
	*out = cmd;
	irq_unlock(key);

	return id < NODE_MAX_NODES && out->target == id &&
		   MESH_CMD_STATUS(out->type_status) == MESH_CMD_PENDING;
}

void cmd_finish(uint8_t counter, uint8_t status)
{
	unsigned int key;

	key = irq_lock();

	// Only if node 0 has not replaced the command while we were carrying it out
	if (cmd.counter == counter && MESH_CMD_STATUS(cmd.type_status) == MESH_CMD_PENDING)
	{
		cmd.type_status = MESH_CMD_TYPE_STATUS(MESH_CMD_TYPE(cmd.type_status), status);
	}

	irq_unlock(key);
}

/* ------------------------------------------------------------------------- */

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

int mesh_cmd_send(uint8_t target, uint8_t type, int32_t value)
{
	unsigned int key;
	uint8_t counter;

	if (node_id_get() != 0)
	{
		return -EPERM; // Only the receiver gives commands
	}

	// Node 0 has no scale, so a command for it makes no sense
	if (target == 0 || target >= NODE_MAX_NODES || type > 0x0F)
	{
		return -EINVAL;
	}

	key = irq_lock();
	cmd.counter++; // From EMPTY this gives 1
	cmd.type_status = MESH_CMD_TYPE_STATUS(type, MESH_CMD_PENDING);
	cmd.target = target;
	cmd.value0 = value;
	cmd.value1 = value >> 8;
	cmd.value2 = value >> 16;
	cmd.value3 = value >> 24;
	counter = cmd.counter;
	irq_unlock(key);

	return counter;
}

bool mesh_cmd_get(struct mesh_cmd *out)
{
	unsigned int key;

	key = irq_lock();
	*out = cmd;
	irq_unlock(key);

	return MESH_CMD_STATUS(out->type_status) != MESH_CMD_EMPTY;
}
