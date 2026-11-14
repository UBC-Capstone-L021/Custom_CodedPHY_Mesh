#include "node_id.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>

static uint8_t node_id = NODE_ID_UNSET;

/* Called by the settings system at boot for each stored "node/..." value. */
static int node_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg)
{
	uint8_t id;

	if (strcmp(name, "id") != 0 || len != sizeof(id)) {
		return -ENOENT;
	}

	if (read_cb(cb_arg, &id, sizeof(id)) != sizeof(id)) {
		return -EIO;
	}

	if (id < NODE_MAX_NODES) {
		node_id = id;
	}

	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(node, "node", NULL, node_settings_set, NULL, NULL);

int node_id_init(void)
{
	int err = settings_subsys_init();

	if (err) {
		return err;
	}

	return settings_load_subtree("node");
}

uint8_t node_id_get(void)
{
	return node_id;
}

int node_id_set(uint8_t id)
{
	int err;

	if (id >= NODE_MAX_NODES) {
		return -EINVAL;
	}

	err = settings_save_one("node/id", &id, sizeof(id));
	if (err) {
		return err;
	}

	node_id = id;

	return 0;
}
