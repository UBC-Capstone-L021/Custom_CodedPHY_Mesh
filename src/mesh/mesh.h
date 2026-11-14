/* Mesh layer: the per-node table and the bundles that spread it. */

#ifndef MESH_H
#define MESH_H

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/toolchain.h>

#include "node_id.h"

/* A node whose counter has not advanced for this long is shown as stale. */
#define MESH_STALE_MS 5000

/* One node's latest reading. This is also exactly how a row travels on air (7 bytes). */
struct mesh_row {
	uint8_t counter;     /* Reading number. Only the owner increments it. Wraps at 255. */
	uint8_t weight0;     /* Weight [7:0]    */
	uint8_t weight1;	 /* Weight [15:8]   */
	uint8_t weight2;	 /* Weight [23:16]  */
	uint8_t weight3;	 /* Weight [31:24]  */
	uint8_t battery_pct; /* 0% - 100% 		*/
	uint8_t ack;         /* Counter of the last command this node carried out (step 6). */
} __packed;

/*
 * Bundle on air:
 *   byte 0      sender ID
 *   bytes 1-2   bitmap, bit n set = row n holds a real reading (little endian)
 *   bytes 3...  NODE_MAX_NODES rows of struct mesh_row, row n belongs to node n
 */
#define MESH_BUNDLE_HEADER_LEN 3
#define MESH_ROW_LEN (sizeof(struct mesh_row))
#define MESH_BUNDLE_LEN (MESH_BUNDLE_HEADER_LEN + NODE_MAX_NODES * sizeof(struct mesh_row))

/* Start the radio and the thread that broadcasts bundles. */
int mesh_init(void);

/* Store a new reading for this board and give it the next counter. Safe from any context. */
void mesh_set_own_reading(int32_t weight_g, uint8_t battery_pct);

/* Copy out what we know about one node. Returns false if we have never heard of it. */
bool mesh_get(uint8_t id, struct mesh_row *row, uint32_t *age_ms);

#endif
