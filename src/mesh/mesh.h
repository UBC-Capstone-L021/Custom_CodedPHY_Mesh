/* Mesh layer: the per-node table and the bundles that spread it. */

#ifndef MESH_H
#define MESH_H

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/toolchain.h>

#include "node_id.h"

/* A node whose counter has not advanced for this long is shown as stale. */
#define MESH_STALE_MS 5000

/* One node's latest reading. This is also exactly how a row travels on air (6 bytes). */
struct mesh_row {
	uint8_t counter;     /* Reading number. Only the owner increments it. Wraps at 255. */
	uint8_t weight0;     /* Weight [7:0]    */
	uint8_t weight1;	 /* Weight [15:8]   */
	uint8_t weight2;	 /* Weight [23:16]  */
	uint8_t weight3;	 /* Weight [31:24]  */
	uint8_t battery_pct; /* 0% - 100% 		*/
} __packed;

/*
 * The command row: one command for one node, carried in every bundle.
 *
 *  - Only node 0 creates a command, by raising the counter.
 *  - Every node relays the row unchanged.
 *  - Only the target carries it out, and only while it is PENDING. It then
 *    changes the status to DONE (or FAILED), and that travels back to node 0.
 *
 * Merge rule: a higher counter wins. With the same counter, a finished status
 * (DONE / FAILED) beats PENDING. That is how the answer gets back.
 */
enum mesh_cmd_type {
	MESH_CMD_NONE = 0,
	MESH_CMD_ZERO = 1,
	MESH_CMD_TARE = 2,
	MESH_CMD_CAL  = 3, /* value = the known weight on the scale, in grams */
};

enum mesh_cmd_status {
	MESH_CMD_EMPTY   = 0, /* Sender holds no command row yet. Ignored by everyone. */
	MESH_CMD_PENDING = 1, /* Waiting for the target. */
	MESH_CMD_DONE    = 2, /* The target carried it out. */
	MESH_CMD_FAILED  = 3, /* The target refused it, e.g. an unknown type. */
};

/* Byte 1 of the command row: type in [3:0], status in [7:4]. */
#define MESH_CMD_TYPE(type_status)   ((type_status) & 0x0F)
#define MESH_CMD_STATUS(type_status) ((type_status) >> 4)
#define MESH_CMD_TYPE_STATUS(type, status) ((uint8_t)(((status) << 4) | ((type) & 0x0F)))

/* Exactly how the command row travels on air (7 bytes). */
struct mesh_cmd {
	uint8_t counter;     /* Command number. Only node 0 raises it. Wraps at 255. */
	uint8_t type_status; /* See MESH_CMD_TYPE / MESH_CMD_STATUS */
	uint8_t target;      /* The only node that may carry it out. 0xFF is kept free for "all nodes". */
	uint8_t value0;      /* Value [7:0]   */
	uint8_t value1;      /* Value [15:8]  */
	uint8_t value2;      /* Value [23:16] */
	uint8_t value3;      /* Value [31:24] */
} __packed;

/*
 * Bundle on air:
 *   byte 0       sender ID
 *   bytes 1-2    bitmap, bit n set = row n holds a real reading (little endian)
 *   bytes 3-98   NODE_MAX_NODES rows of struct mesh_row, row n belongs to node n
 *   bytes 99-105 the command row, struct mesh_cmd, always present
 */
#define MESH_BUNDLE_HEADER_LEN 3
#define MESH_ROW_LEN (sizeof(struct mesh_row))
#define MESH_CMD_LEN (sizeof(struct mesh_cmd))
#define MESH_CMD_OFFSET (MESH_BUNDLE_HEADER_LEN + NODE_MAX_NODES * MESH_ROW_LEN)
#define MESH_BUNDLE_LEN (MESH_CMD_OFFSET + MESH_CMD_LEN)

/* Start the radio and the thread that broadcasts bundles. */
int mesh_init(void);

/* Store a new reading for this board and give it the next counter. Safe from any context. */
void mesh_set_own_reading(int32_t weight_g, uint8_t battery_pct);

/* Copy out what we know about one node. Returns false if we have never heard of it. */
bool mesh_get(uint8_t id, struct mesh_row *row, uint32_t *age_ms);

/*
 * Node 0 only: replace the command in circulation with a new one for target.
 * Returns the new command counter, or a negative error code.
 */
int mesh_cmd_send(uint8_t target, uint8_t type, int32_t value);

/* Copy out the command row we hold. Returns false if we hold none yet. */
bool mesh_cmd_get(struct mesh_cmd *cmd);

/* Our listen list: bit n set = we switch the radio on for node n's slot. */
uint16_t mesh_listen_list(void);

#endif
