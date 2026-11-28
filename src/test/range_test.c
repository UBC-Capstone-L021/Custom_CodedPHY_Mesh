/*
 * RANGE TESTING ONLY. Not part of the mesh. See range_test.h.
 * Built only when CONFIG_RANGE_TEST=y.
 */

#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/printk.h>

#include "mesh.h"
#include "node_id.h"
#include "sync.h"
#include "range_test.h"

/* Maximum range is where loss goes ABOVE this, in percent. */
#define MAX_LOSS_PCT 1

#define DEFAULT_SECONDS 60
#define MAX_SECONDS 600
#define PROGRESS_S 10

/*
 * Below this many bundles a stop cannot tell 1 % from 0 %. With no loss in
 * 300 bundles, the true loss is below 1 % with 95 % confidence ("rule of
 * three": 3 / 300). One bundle per 160 ms frame makes 300 bundles 48 s.
 */
#define MIN_BUNDLES 300

/* How many stops `range csv` can reprint. */
#define MAX_STOPS 48

/* ---- sending side: our own bundle number --------------------------------- */

/* Number of bundles this board has really sent. Only the mesh thread touches it. */
static uint32_t own_seq;

void range_test_before_send(void)
{
	uint8_t id = node_id_get();

	/*
	 * Called every frame, even when sync then says "stay quiet". That keeps
	 * our own row known, which node 0 needs before it may send at all.
	 * The battery field keeps the usual fake value.
	 */
	mesh_set_own_reading((int32_t)own_seq, 100 - id);
}

void range_test_sent(bool ok)
{
	if (ok)
	{
		own_seq++;
	}
}

/* ---- receiving side: what arrived from each node, during one stop -------- */

struct peer
{
	uint32_t received;    /* Bundles that arrived, each number counted once */
	uint32_t first_seq;   /* First bundle number seen in the current segment */
	uint32_t last_seq;    /* Last bundle number seen */
	uint32_t sent_before; /* Bundles sent in earlier segments (the node rebooted) */
	uint32_t reboots;
	int32_t rssi_sum;
	int8_t rssi_min;
	int8_t rssi_max;
	int64_t last_rx_us;
	int64_t longest_gap_us;
};

/* Written in the radio interrupt while `measuring`, read by the shell with irq_lock. */
static struct peer peers[NODE_MAX_NODES];
static bool measuring;
static int64_t measure_start_us;

void range_test_rx(const uint8_t *data, int8_t rssi_dbm, int64_t rx_end_us)
{
	uint8_t sender = data[0];
	uint16_t known = (uint16_t)data[2] << 8 | data[1];
	struct mesh_row row;

	if (!measuring || sender == node_id_get() || !(known & BIT(sender)))
	{
		return;
	}

	// The sender's own row carries its bundle number in the weight field
	memcpy(&row, &data[MESH_BUNDLE_HEADER_LEN + sender * MESH_ROW_LEN], MESH_ROW_LEN);

	uint32_t seq = (uint32_t)row.weight3 << 24 | (uint32_t)row.weight2 << 16 |
				   (uint32_t)row.weight1 << 8 | (uint32_t)row.weight0;
	struct peer *p = &peers[sender];

	if (p->received == 0)
	{
		p->first_seq = seq;
		p->rssi_min = rssi_dbm;
		p->rssi_max = rssi_dbm;
		p->longest_gap_us = rx_end_us - measure_start_us;
	}
	else if (seq == p->last_seq)
	{
		return; // The same bundle again (a send that failed late): not a new one
	}
	else if (seq < p->last_seq)
	{
		// The sender rebooted and counts from 0 again: close the old segment
		p->sent_before += p->last_seq - p->first_seq + 1;
		p->first_seq = seq;
		p->reboots++;
	}

	if (p->received > 0)
	{
		int64_t gap_us = rx_end_us - p->last_rx_us;

		if (gap_us > p->longest_gap_us)
		{
			p->longest_gap_us = gap_us;
		}
	}

	p->last_seq = seq;
	p->last_rx_us = rx_end_us;
	p->received++;
	p->rssi_sum += rssi_dbm;

	if (rssi_dbm < p->rssi_min)
	{
		p->rssi_min = rssi_dbm;
	}
	if (rssi_dbm > p->rssi_max)
	{
		p->rssi_max = rssi_dbm;
	}
}

/* ---- results ------------------------------------------------------------- */

struct stop
{
	uint16_t distance_m;
	uint8_t peer;
	uint16_t seconds;
	uint32_t expected; /* Bundles the stop should hold: one per frame, less one for the edges */
	uint32_t sent;     /* Bundles the far board says it sent while we heard it */
	uint32_t received;
	int32_t rssi_min;
	int32_t rssi_mean_x10; /* Tenths of a dBm */
	int32_t rssi_max;
	uint32_t longest_gap_ms;
};

static struct stop stops[MAX_STOPS];
static int stop_count;

static uint32_t peer_sent(const struct peer *p)
{
	return p->received == 0 ? 0 : p->sent_before + (p->last_seq - p->first_seq + 1);
}

/* One bundle per frame, less one because the stop's edges cut a frame. */
static uint32_t expected_bundles(uint16_t seconds)
{
	uint32_t n = (uint32_t)((int64_t)seconds * 1000000 / SYNC_FRAME_US);

	return n > 0 ? n - 1 : 0;
}

/*
 * What the loss is counted against: the bundles the far board says it sent,
 * or the bundles the stop should hold, whichever is more. The second one
 * catches time we cannot see in the numbers: before the first bundle that
 * arrived, after the last one, and while the far board was quiet because it
 * lost us. For finding the range, all of that is the link failing.
 */
static uint32_t stop_total(const struct stop *s)
{
	return MAX(s->sent, s->expected);
}

static uint32_t stop_lost(const struct stop *s)
{
	return stop_total(s) - s->received;
}

/* Lost bundles in hundredths of a percent. No bundle at all counts as 100 %. */
static uint32_t loss_x100(const struct stop *s)
{
	uint32_t total = stop_total(s);

	if (total == 0)
	{
		return 10000;
	}

	return (uint32_t)(((uint64_t)stop_lost(s) * 10000 + total / 2) / total);
}

static bool stop_passes(const struct stop *s)
{
	// Loss above 1 % fails. Integer form of (lost / total) > MAX_LOSS_PCT / 100.
	return s->received > 0 && (uint64_t)stop_lost(s) * 100 <= (uint64_t)stop_total(s) * MAX_LOSS_PCT;
}

static void print_header(const struct shell *sh)
{
	shell_print(sh, "RANGE_HEADER,distance_m,peer,seconds,expected,sent,received,lost,loss_pct,"
					"rssi_min_dbm,rssi_mean_dbm,rssi_max_dbm,longest_gap_ms,result");
}

static void print_stop(const struct shell *sh, const struct stop *s)
{
	uint32_t loss = loss_x100(s);
	int32_t mean = s->rssi_mean_x10;
	char peer_str[4] = "";
	char rssi_str[32] = ",,"; /* min,mean,max: left empty when nothing arrived */

	if (s->peer < NODE_MAX_NODES)
	{
		snprintk(peer_str, sizeof(peer_str), "%u", s->peer);
	}

	if (s->received > 0)
	{
		snprintk(rssi_str, sizeof(rssi_str), "%d,%s%d.%d,%d", (int)s->rssi_min,
				 mean < 0 ? "-" : "", abs(mean) / 10, abs(mean) % 10, (int)s->rssi_max);
	}

	shell_print(sh, "RANGE,%u,%s,%u,%u,%u,%u,%u,%u.%02u,%s,%u,%s", s->distance_m, peer_str,
				s->seconds, s->expected, s->sent, s->received, stop_lost(s), loss / 100,
				loss % 100,
				rssi_str, s->longest_gap_ms, stop_passes(s) ? "PASS" : "FAIL");
}

static void print_all(const struct shell *sh)
{
	print_header(sh);

	for (int i = 0; i < stop_count; i++)
	{
		print_stop(sh, &stops[i]);
	}
}

/* ---- shell command --------------------------------------------------------- */

static int measure(const struct shell *sh, uint16_t distance_m, uint16_t seconds)
{
	static struct peer result[NODE_MAX_NODES];
	unsigned int key;
	uint8_t own_id = node_id_get();

	key = irq_lock();
	memset(peers, 0, sizeof(peers));
	measure_start_us = sync_now_us();
	measuring = true;
	irq_unlock(key);

	shell_print(sh, "Measuring at %u m for %u s. Keep both boards still.", distance_m, seconds);

	for (uint16_t done_s = 0; done_s < seconds;)
	{
		uint16_t step_s = MIN(PROGRESS_S, seconds - done_s);

		k_sleep(K_SECONDS(step_s));
		done_s += step_s;

		if (done_s >= seconds)
		{
			break;
		}

		key = irq_lock();
		memcpy(result, peers, sizeof(result));
		irq_unlock(key);

		for (uint8_t id = 0; id < NODE_MAX_NODES; id++)
		{
			uint32_t sent = peer_sent(&result[id]);

			if (sent > 0)
			{
				uint32_t total = MAX(sent, expected_bundles(done_s));

				shell_print(sh, "  %3u s  node %u: %u of %u arrived, %u lost", done_s, id,
							result[id].received, total, total - result[id].received);
			}
		}
	}

	key = irq_lock();
	measuring = false;
	memcpy(result, peers, sizeof(result));
	irq_unlock(key);

	int64_t end_us = sync_now_us();
	int found = 0;

	print_header(sh);

	for (uint8_t id = 0; id < NODE_MAX_NODES; id++)
	{
		struct peer *p = &result[id];

		if (id == own_id || p->received == 0)
		{
			continue;
		}

		// The time from the last bundle to the end of the stop is a gap too
		int64_t tail_us = end_us - p->last_rx_us;
		int64_t gap_us = MAX(p->longest_gap_us, tail_us);

		struct stop s = {
			.distance_m = distance_m,
			.peer = id,
			.seconds = seconds,
			.expected = expected_bundles(seconds),
			.sent = peer_sent(p),
			.received = p->received,
			.rssi_min = p->rssi_min,
			.rssi_mean_x10 = (int32_t)((p->rssi_sum * 10 + (p->rssi_sum < 0 ? -1 : 1) *
															   (int32_t)p->received / 2) /
									   (int32_t)p->received),
			.rssi_max = p->rssi_max,
			.longest_gap_ms = (uint32_t)(gap_us / 1000),
		};

		print_stop(sh, &s);
		found++;

		if (stop_count < MAX_STOPS)
		{
			stops[stop_count++] = s;
		}

		if (p->reboots)
		{
			shell_warn(sh, "node %u rebooted %u time(s) during this stop", id, p->reboots);
		}
		if (s.expected < MIN_BUNDLES)
		{
			shell_warn(sh, "only %u bundles expected, too few to judge 1 %%. Measure longer.",
					   s.expected);
		}
		if (s.sent < s.expected)
		{
			shell_warn(sh, "node %u sent only %u of the %u bundles expected: it was quiet or "
						   "out of reach part of the time. Counted as lost.",
					   id, s.sent, s.expected);
		}
	}

	if (found == 0)
	{
		// Nothing heard at all: record it, so the graph shows where the link ended
		struct stop s = {
			.distance_m = distance_m,
			.peer = 0xFF,
			.seconds = seconds,
			.expected = expected_bundles(seconds),
			.longest_gap_ms = (uint32_t)seconds * 1000,
		};

		print_stop(sh, &s);

		if (stop_count < MAX_STOPS)
		{
			stops[stop_count++] = s;
		}

		shell_warn(sh, "No bundle from any other board in %u s", seconds);
	}

	if (stop_count >= MAX_STOPS)
	{
		shell_warn(sh, "Result memory full (%d stops): `range csv` shows only the first %d",
				   MAX_STOPS, MAX_STOPS);
	}

	shell_print(sh, "RANGE_END");

	return 0;
}

static int cmd_range(const struct shell *sh, size_t argc, char **argv)
{
	char *end;

	if (strcmp(argv[1], "csv") == 0)
	{
		print_all(sh);
		shell_print(sh, "RANGE_END");
		return 0;
	}

	if (strcmp(argv[1], "clear") == 0)
	{
		stop_count = 0;
		shell_print(sh, "Cleared");
		return 0;
	}

	unsigned long distance_m = strtoul(argv[1], &end, 10);

	if (*end != '\0' || distance_m > UINT16_MAX)
	{
		shell_error(sh, "Use: range <distance_m> [seconds], range csv, or range clear");
		return -EINVAL;
	}

	unsigned long seconds = DEFAULT_SECONDS;

	if (argc > 2)
	{
		seconds = strtoul(argv[2], &end, 10);

		if (*end != '\0' || seconds == 0 || seconds > MAX_SECONDS)
		{
			shell_error(sh, "Seconds must be 1-%d", MAX_SECONDS);
			return -EINVAL;
		}
	}

	return measure(sh, (uint16_t)distance_m, (uint16_t)seconds);
}

SHELL_CMD_ARG_REGISTER(range, NULL,
					   "Range test: range <distance_m> [seconds] | range csv | range clear",
					   cmd_range, 2, 1);
