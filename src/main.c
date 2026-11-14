#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "node_id.h"
#include "radio.h"

/* Step 1 test only: every board sends a counter once a second and prints what it hears. */

static void on_rx(const uint8_t *data, uint8_t len, int8_t rssi_dbm)
{
	uint32_t count = 0;

	if (len == sizeof(count)) {
		memcpy(&count, data, sizeof(count));
	}
	printk("RX len=%u count=%u rssi=%d dBm\n", len, count, rssi_dbm);
}

int main(void)
{
	uint32_t count = 0;
	int err;

	err = node_id_init();
	if (err) {
		printk("node_id_init failed: %d\n", err);
	}
	printk("node id: %u\n", node_id_get());

	err = radio_init(on_rx);
	if (err) {
		printk("radio_init failed: %d\n", err);
		return 0;
	}
	printk("radio up\n");

	while (1) {
		err = radio_send((const uint8_t *)&count, sizeof(count));
		printk("TX count=%u err=%d\n", count, err);
		count++;
		k_sleep(K_SECONDS(1));
	}

	return 0;
}
