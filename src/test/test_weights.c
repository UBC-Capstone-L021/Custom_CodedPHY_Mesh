/*
 * Test only: fake weight readings, one per second.
 * Replace this file with the real scale driver later.
 */

#include <zephyr/kernel.h>

#include "mesh.h"
#include "test_weights.h"

static void tick(struct k_timer *timer)
{
	static uint32_t seconds;
	uint8_t id = node_id_get();

	/* Node 3 reports 3000..3099 g, so each node is easy to recognise and visibly changing. */
	mesh_set_own_reading(id * 1000 + seconds % 100, 100 - id);
	seconds++;
}

static K_TIMER_DEFINE(weight_timer, tick, NULL);

void test_weights_start(void)
{
	/* The range test uses the reading for its bundle number instead. */
	if (IS_ENABLED(CONFIG_RANGE_TEST))
	{
		return;
	}

	k_timer_start(&weight_timer, K_SECONDS(1), K_SECONDS(1));
}
