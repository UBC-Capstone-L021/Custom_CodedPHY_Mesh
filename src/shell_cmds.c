/* Shell commands typed over the USB serial port. */

#include <stdlib.h>

#include <zephyr/shell/shell.h>

#include "node_id.h"

static int cmd_id(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t id = node_id_get();

	if (id == NODE_ID_UNSET) {
		shell_print(sh, "ID not set. Use: id set <0-%d>", NODE_MAX_NODES - 1);
	} else {
		shell_print(sh, "ID %u%s", id, id == 0 ? " (receiver)" : "");
	}

	return 0;
}

static int cmd_id_set(const struct shell *sh, size_t argc, char **argv)
{
	char *end;
	unsigned long id = strtoul(argv[1], &end, 10);
	int err;

	if (*end != '\0' || id >= NODE_MAX_NODES) {
		shell_error(sh, "ID must be 0-%d", NODE_MAX_NODES - 1);
		return -EINVAL;
	}

	err = node_id_set((uint8_t)id);
	if (err) {
		shell_error(sh, "Could not store ID (err %d)", err);
		return err;
	}

	shell_print(sh, "ID set to %lu", id);

	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_id,
	SHELL_CMD_ARG(set, NULL, "Store this board's ID: id set <n>", cmd_id_set, 2, 0),
	SHELL_SUBCMD_SET_END
);

SHELL_CMD_REGISTER(id, &sub_id, "Show this board's ID", cmd_id);
