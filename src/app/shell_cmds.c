/* Shell commands typed over the USB serial port. */

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

#include "mesh.h"
#include "node_id.h"
#include "relay_test.h" /* Relay testing only. Empty when CONFIG_RELAY_TEST=n. */

static int cmd_id(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t id = node_id_get();

	if (id == NODE_ID_UNSET)
	{
		shell_print(sh, "ID not set. Use: id set <0-%d>", NODE_MAX_NODES - 1);
	}
	else
	{
		shell_print(sh, "ID %u%s", id, id == 0 ? " (receiver)" : "");
	}

	return 0;
}

static int cmd_id_set(const struct shell *sh, size_t argc, char **argv)
{
	char *end;
	unsigned long id = strtoul(argv[1], &end, 10);
	int err;

	if (*end != '\0' || id >= NODE_MAX_NODES)
	{
		shell_error(sh, "ID must be 0-%d", NODE_MAX_NODES - 1);
		return -EINVAL;
	}

	err = node_id_set((uint8_t)id);
	if (err)
	{
		shell_error(sh, "Could not store ID (err %d)", err);
		return err;
	}

	shell_print(sh, "ID set to %lu", id);

	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_id,
							   SHELL_CMD_ARG(set, NULL, "Store this board's ID: id set <n>", cmd_id_set, 2, 0),
							   SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(id, &sub_id, "Show this board's ID", cmd_id);

static int cmd_cmd(const struct shell *sh, size_t argc, char **argv);

#define SHOW_REPEATS 5 /* `show` prints the table this many times, one second apart */

static void show_table(const struct shell *sh)
{
	shell_print(sh, " id  weight(g)  batt  count  age(ms)%s",
				IS_ENABLED(CONFIG_RELAY_TEST) ? "     via  rssi" : "");

	for (uint8_t id = 0; id < NODE_MAX_NODES; id++)
	{
		struct mesh_row row;
		uint32_t age_ms;

		if (!mesh_get(id, &row, &age_ms))
		{
			continue;
		}
		int32_t weight_g =  (uint32_t)row.weight3 << 24 |
							(uint32_t)row.weight2 << 16 |
							(uint32_t)row.weight1 << 8  |
							(uint32_t)row.weight0;

		// Relay testing only, both stay empty when it is off
		char via[8] = "";
		char rssi[8] = "";
		relay_test_via_str(id, via, sizeof(via));
		relay_test_rssi_str(id, rssi, sizeof(rssi));

		shell_print(sh, "%3u  %9d  %4u  %5u  %7u  %6s  %4s%s", id, (int)weight_g,
					row.battery_pct, row.counter, age_ms, via, rssi,
					age_ms > MESH_STALE_MS ? "  STALE" : "");
	}

	// The command row: on node 0 this shows when the target's answer has arrived
	cmd_cmd(sh, 0, NULL);

	// Whose slots this board switches its radio on for
	if (node_id_get() == 0)
	{
		shell_print(sh, "listen: every slot (receiver)");
		return;
	}

	uint16_t list = mesh_listen_list();

	shell_fprintf(sh, SHELL_NORMAL, "listen:");
	for (uint8_t id = 0; id < NODE_MAX_NODES; id++)
	{
		if (list & (uint16_t)(1u) << id)
		{
			shell_fprintf(sh, SHELL_NORMAL, " %u", id);
		}
	}
	shell_fprintf(sh, SHELL_NORMAL, "%s\n", list ? "" : " nobody (scan frames only)");
}

static int cmd_show(const struct shell *sh, size_t argc, char **argv)
{
	// Live view: the shell is busy until the last table is printed
	for (int i = 0; i < SHOW_REPEATS; ++i)
	{
		if (i > 0)
		{
			k_sleep(K_SECONDS(1));
			shell_print(sh, "");
		}

		show_table(sh);
	}

	return 0;
}

SHELL_CMD_REGISTER(show, NULL, "Show the latest reading known for every node", cmd_show);

/* ---- Commands to one node, typed on node 0 ------------------------------ */

/* How long to wait for the target's answer. Out and back over 5 hops is about 10 frames (1.6 s). */
#define CMD_TIMEOUT_MS 5000
#define CMD_POLL_MS 50

static const char *const cmd_status_names[] = {"empty", "pending", "done", "failed"};

static int32_t cmd_value(const struct mesh_cmd *cmd)
{
	return (int32_t)((uint32_t)cmd->value3 << 24 | (uint32_t)cmd->value2 << 16 |
					 (uint32_t)cmd->value1 << 8 | (uint32_t)cmd->value0);
}

/* Send a command, then wait until the target's answer comes back or the time runs out. */
static int cmd_send_and_wait(const struct shell *sh, const char *target_arg, uint8_t type,
							 int32_t value)
{
	char *end;
	unsigned long target = strtoul(target_arg, &end, 10);

	if (node_id_get() != 0)
	{
		shell_error(sh, "Only the receiver (ID 0) gives commands");
		return -EPERM;
	}

	if (*end != '\0' || target == 0 || target >= NODE_MAX_NODES)
	{
		shell_error(sh, "Target must be 1-%d", NODE_MAX_NODES - 1);
		return -EINVAL;
	}

	int counter = mesh_cmd_send((uint8_t)target, type, value);

	if (counter < 0)
	{
		shell_error(sh, "Could not send the command (err %d)", counter);
		return counter;
	}

	shell_print(sh, "cmd #%d sent to node %lu, waiting...", counter, target);

	for (int waited_ms = 0; waited_ms < CMD_TIMEOUT_MS; waited_ms += CMD_POLL_MS)
	{
		struct mesh_cmd cmd;

		k_sleep(K_MSEC(CMD_POLL_MS));
		mesh_cmd_get(&cmd);

		if (cmd.counter != (uint8_t)counter)
		{
			shell_error(sh, "cmd #%d was replaced by #%u", counter, cmd.counter);
			return -ECANCELED;
		}

		uint8_t status = MESH_CMD_STATUS(cmd.type_status);

		if (status == MESH_CMD_DONE)
		{
			shell_print(sh, "cmd #%d done by node %lu after %d ms", counter, target,
						waited_ms + CMD_POLL_MS);
			return 0;
		}

		if (status == MESH_CMD_FAILED)
		{
			shell_error(sh, "cmd #%d refused by node %lu", counter, target);
			return -EIO;
		}
	}

	/* Withdraw it with an empty command, so the target cannot carry it out late. */
	mesh_cmd_send((uint8_t)target, MESH_CMD_NONE, 0);

	shell_error(sh, "cmd #%d: no answer from node %lu within %d ms, withdrawn", counter,
				target, CMD_TIMEOUT_MS);

	return -ETIMEDOUT;
}

static int cmd_zero(const struct shell *sh, size_t argc, char **argv)
{
	return cmd_send_and_wait(sh, argv[1], MESH_CMD_ZERO, 0);
}

static int cmd_tare(const struct shell *sh, size_t argc, char **argv)
{
	return cmd_send_and_wait(sh, argv[1], MESH_CMD_TARE, 0);
}

static int cmd_cal(const struct shell *sh, size_t argc, char **argv)
{
	char *end;
	long long grams = strtoll(argv[2], &end, 10);

	if (*end != '\0' || grams <= 0 || grams > INT32_MAX)
	{
		shell_error(sh, "Weight must be a whole number of grams above 0");
		return -EINVAL;
	}

	return cmd_send_and_wait(sh, argv[1], MESH_CMD_CAL, (int32_t)grams);
}

/* `cmd` alone: show the command row this board holds. */
static int cmd_cmd(const struct shell *sh, size_t argc, char **argv)
{
	struct mesh_cmd cmd;

	if (!mesh_cmd_get(&cmd))
	{
		shell_print(sh, "No command held");
		return 0;
	}

	uint8_t status = MESH_CMD_STATUS(cmd.type_status);

	shell_print(sh, "cmd #%u  type %u  target %u  value %d  %s", cmd.counter,
				MESH_CMD_TYPE(cmd.type_status), cmd.target, (int)cmd_value(&cmd),
				status < ARRAY_SIZE(cmd_status_names) ? cmd_status_names[status] : "?");

	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_cmd,
							   SHELL_CMD_ARG(zero, NULL, "Zero a scale: cmd zero <id>", cmd_zero, 2, 0),
							   SHELL_CMD_ARG(tare, NULL, "Tare a scale: cmd tare <id>", cmd_tare, 2, 0),
							   SHELL_CMD_ARG(cal, NULL, "Calibrate a scale: cmd cal <id> <grams>", cmd_cal, 3, 0),
							   SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(cmd, &sub_cmd, "Show the command row, or send one (receiver only)", cmd_cmd);
