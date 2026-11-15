/*
 * RELAY TESTING ONLY. Not part of the mesh. See relay_test.h.
 * Built only when CONFIG_RELAY_TEST=y.
 */

#include <stdlib.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/printk.h>

#include "node_id.h"
#include "relay_test.h"

/* ---- block: pretend a node is out of range ------------------------------ */

/* Bit n set = drop every packet sent by node n. RAM only, cleared by a reboot. */
static uint16_t blocked;

/* ---- via: who did we learn each row from -------------------------------- */

static uint8_t via[NODE_MAX_NODES] = {[0 ... NODE_MAX_NODES - 1] = NODE_ID_UNSET};

void relay_test_learned(uint8_t id, uint8_t sender_id)
{
	via[id] = sender_id;
}

void relay_test_via_str(uint8_t id, char *out, size_t out_len)
{
	if (via[id] == NODE_ID_UNSET)
	{
		snprintk(out, out_len, "-"); // Our own row, or nothing learned yet
	}
	else if (via[id] == id)
	{
		snprintk(out, out_len, "direct"); // Heard from the node itself
	}
	else
	{
		snprintk(out, out_len, "%u", via[id]); // Relayed by this node
	}
}

/* ---- rssi: signal strength of the last packet heard from each node ------ */

static int8_t rssi[NODE_MAX_NODES];
static uint16_t rssi_known; /* Bit n set = rssi[n] holds a real value */

void relay_test_rssi_str(uint8_t id, char *out, size_t out_len)
{
	if (rssi_known & (uint16_t)(1u) << id)
	{
		snprintk(out, out_len, "%d", rssi[id]);
	}
	else
	{
		snprintk(out, out_len, "-"); // Never heard this node's own radio
	}
}

/* ---- hook called by mesh.c for every received packet -------------------- */

bool relay_test_rx(const uint8_t *data, uint8_t len, int8_t rssi_dbm)
{
	// Byte 0 of every bundle is the sender's ID
	uint8_t sender = len > 0 ? data[0] : NODE_ID_UNSET;

	if (sender >= NODE_MAX_NODES)
	{
		return false; // Not ours to judge, the mesh code rejects it
	}

	if (blocked & (uint16_t)(1u) << sender)
	{
		return true; // Dropped, and its RSSI is not recorded
	}

	rssi[sender] = rssi_dbm;
	rssi_known |= (uint16_t)(1u) << sender;

	return false;
}

/* ---- shell commands ----------------------------------------------------- */

static void print_blocked(const struct shell *sh)
{
	if (blocked == 0)
	{
		shell_print(sh, "Blocked: none");
		return;
	}

	shell_fprintf(sh, SHELL_NORMAL, "Blocked:");
	for (int i = 0; i < NODE_MAX_NODES; ++i)
	{
		if (blocked & (uint16_t)(1u) << i)
		{
			shell_fprintf(sh, SHELL_NORMAL, " %d", i);
		}
	}
	shell_fprintf(sh, SHELL_NORMAL, "\n");
}

static int set_blocked(const struct shell *sh, const char *arg, bool block)
{
	char *end;
	unsigned long id = strtoul(arg, &end, 10);

	if (*end != '\0' || id >= NODE_MAX_NODES)
	{
		shell_error(sh, "ID must be 0-%d", NODE_MAX_NODES - 1);
		return -EINVAL;
	}

	if (block)
	{
		blocked |= (uint16_t)(1u) << id;
	}
	else
	{
		blocked &= ~((uint16_t)(1u) << id);
	}

	print_blocked(sh);

	return 0;
}

static int cmd_block(const struct shell *sh, size_t argc, char **argv)
{
	if (argc < 2)
	{
		print_blocked(sh);
		return 0;
	}

	return set_blocked(sh, argv[1], true);
}

static int cmd_unblock(const struct shell *sh, size_t argc, char **argv)
{
	return set_blocked(sh, argv[1], false);
}

SHELL_CMD_ARG_REGISTER(block, NULL, "Relay test: ignore packets from a node: block <id>",
					   cmd_block, 1, 1);
SHELL_CMD_ARG_REGISTER(unblock, NULL, "Relay test: hear a node again: unblock <id>",
					   cmd_unblock, 2, 0);
