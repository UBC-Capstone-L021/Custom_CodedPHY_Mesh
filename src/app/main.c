#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "mesh.h"
#include "node_id.h"
#include "ram_pwrdn.h"
#include "test_weights.h"

int main(void)
{
	power_down_unused_ram();

	int err;
	
	err = node_id_init();
	if (err) {
		printk("node_id_init failed: %d\n", err);
	}

	if (node_id_get() == NODE_ID_UNSET) {
		printk("node id not set, listening only. Use: id set <n>\n");
	} else {
		printk("node id: %u\n", node_id_get());
	}

	err = mesh_init();
	if (err) {
		printk("mesh_init failed: %d\n", err);
		return 0;
	}

	test_weights_start();

	return 0;
}
