/*
 * Node ID: a small number set once per board with the `id set` shell command
 * and kept in flash. ID 0 is the receiver.
 */
#ifndef NODE_ID_H_
#define NODE_ID_H_

#include <stdint.h>

#define NODE_MAX_NODES 16   /* IDs 0..15; also the number of slots per frame later */
#define NODE_ID_UNSET  0xFF /* fresh board, no ID stored yet */

/* Load the stored ID from flash. Call once at boot. */
int node_id_init(void);

/* Current ID, or NODE_ID_UNSET. */
uint8_t node_id_get(void);

/* Store a new ID in flash. Takes effect immediately. */
int node_id_set(uint8_t id);

#endif /* NODE_ID_H_ */
