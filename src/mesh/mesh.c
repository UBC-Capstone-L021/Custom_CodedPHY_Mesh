/* Mesh layer: the thread that sends bundles and the handler for received ones. */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "mesh.h"
#include "table.h"
#include "listen.h"
#include "radio.h"
#include "sync.h"

#include "relay_test.h"
#include "sync_test.h"
#include "radio_timing_test.h"
#include "range_test.h"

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
		listen_heard(data[0]);

		/* Sync testing */
		sync_test_heard(data[0]);

		/* Range testing */
		range_test_rx(data, rssi_dbm, rx_end_us);
	}

	/* Already in the radio interrupt, so nothing else touches the table. */
	bundle_merge(data, len);
}

/*
 * Carry out a command addressed to this node and return its new status.
 * Step 6 connects ZERO, TARE and CAL to the scale. For now they are only
 * printed and reported DONE, so the answer can be seen arriving at node 0.
 */
static uint8_t cmd_run(const struct mesh_cmd *cmd)
{
	uint8_t type = MESH_CMD_TYPE(cmd->type_status);
	int32_t value = (int32_t)((uint32_t)cmd->value3 << 24 | (uint32_t)cmd->value2 << 16 |
							  (uint32_t)cmd->value1 << 8 | (uint32_t)cmd->value0);

	switch (type)
	{
	case MESH_CMD_NONE:
		return MESH_CMD_DONE; /* Node 0 withdrew a command: nothing to do. */
	case MESH_CMD_ZERO:
	case MESH_CMD_TARE:
	case MESH_CMD_CAL:
		printk("cmd %u: type %u value %d\n", cmd->counter, type, (int)value);
		return MESH_CMD_DONE;
	default:
		printk("cmd %u: unknown type %u\n", cmd->counter, type);
		return MESH_CMD_FAILED;
	}
}

/*
 * Commands run in their own low-priority work queue, so a slow command (a
 * real scale, printing) can never make the mesh thread late for a slot.
 */
static K_THREAD_STACK_DEFINE(cmd_stack, 1024);
static struct k_work_q cmd_queue;
static struct k_work cmd_work;
static struct mesh_cmd cmd_to_run;

static void cmd_work_fn(struct k_work *work)
{
	ARG_UNUSED(work);

	cmd_finish(cmd_to_run.counter, cmd_run(&cmd_to_run));
}

/* Hand a pending command for us to the work queue, unless one is still running. */
static void cmd_check(void)
{
	struct mesh_cmd cmd;

	if (k_work_busy_get(&cmd_work) == 0 && cmd_take_pending(&cmd))
	{
		cmd_to_run = cmd;
		k_work_submit_to_queue(&cmd_queue, &cmd_work);
	}
}

/* ------------------------------------------------------------------------- */

/* radio_init() starts the radio listening. */
static bool rx_is_on = true;

/* Switch the radio on or off, only when that changes something. */
static void set_listen(bool on)
{
	if (on == rx_is_on)
	{
		return;
	}

	if (on)
	{
		radio_rx_on();
	}
	else
	{
		radio_rx_off();
	}

	rx_is_on = on;
}

static void sleep_until(int64_t t_us)
{
	int64_t wait_us = t_us - sync_now_us();

	if (wait_us > 0)
	{
		k_sleep(K_USEC(wait_us));
	}
}

/* Our own slot: send our bundle, if we are allowed to. */
static void send_bundle(void)
{
	static uint8_t buf[MESH_BUNDLE_LEN];
	unsigned int key;
	uint8_t len;

	/* Range testing: our next bundle number becomes our reading */
	range_test_before_send();

	if (!sync_may_send())
	{
		return; /* Quiet for now: try again next frame. */
	}

	int64_t send_start_us = sync_now_us(); /* Radio timing testing */

	key = irq_lock();
	len = bundle_build(buf);
	irq_unlock(key);

	if (len != MESH_BUNDLE_LEN)
	{
		return;
	}

	/* Goes back to listening afterwards only if the radio was listening before. */
	int err = radio_send(buf, len);

	/* Radio timing testing */
	if (!err)
	{
		radio_timing_test_send(sync_now_us() - send_start_us);
	}

	/* Sync testing */
	sync_test_sent(err == 0);

	/* Range testing */
	range_test_sent(err == 0);
}

static K_THREAD_STACK_DEFINE(mesh_stack, 1024);
static struct k_thread mesh_thread;

/*
 * Wakes once per slot, SYNC_LISTEN_EARLY_US before it starts:
 *  - our own slot: end of our frame, then send
 *  - anyone else's slot: radio on if that node is on our listen list, else off
 */
static void mesh_thread_fn(void *p1, void *p2, void *p3)
{
	while (1)
	{
		uint8_t id = node_id_get();
		int64_t slot_start_us;
		uint8_t slot;

		if (id >= NODE_MAX_NODES)
		{
			/* No ID yet: listen */
			set_listen(true);
			k_sleep(K_SECONDS(1));
			continue;
		}

		if (!sync_next_slot(sync_now_us() + SYNC_LISTEN_EARLY_US, &slot_start_us, &slot))
		{
			/* No timing yet: listen to everything until we hear a bundle */
			set_listen(true);
			k_sleep(K_USEC(SYNC_SLOT_US));
			continue;
		}

		sleep_until(slot_start_us - SYNC_LISTEN_EARLY_US);

		if (slot == id)
		{
			listen_frame_end();
			cmd_check(); /* An answer is ready for a later bundle. */

			sleep_until(slot_start_us);
			send_bundle();
		}
		else
		{
			set_listen(listen_wanted(slot));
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

	k_work_queue_start(&cmd_queue, cmd_stack, K_THREAD_STACK_SIZEOF(cmd_stack),
					   K_PRIO_PREEMPT(10), NULL);
	k_work_init(&cmd_work, cmd_work_fn);

	k_thread_create(&mesh_thread, mesh_stack, K_THREAD_STACK_SIZEOF(mesh_stack),
					mesh_thread_fn, NULL, NULL, NULL, K_PRIO_PREEMPT(5), 0, K_NO_WAIT);

	return 0;
}
