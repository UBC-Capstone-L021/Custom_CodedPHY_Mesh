/*
 * Table layer: what this board believes about every node, and how that
 * belief is turned into a bundle and back. Used only by mesh.c.
 * The public part (mesh_get, mesh_set_own_reading) is declared in mesh.h.
 */
#ifndef TABLE_H
#define TABLE_H

#include <stdbool.h>
#include <stdint.h>

#include "mesh.h"

/*
 * Table -> bytes. Fills buf (MESH_BUNDLE_LEN bytes) and returns how many bytes
 * to send; 0 sends nothing. The caller must hold irq_lock: the radio interrupt
 * writes the table.
 */
uint8_t bundle_build(uint8_t *buf);

/*
 * Bytes -> table. Called from the radio interrupt for every packet that passed
 * the CRC. Ignores anything that is not a valid bundle.
 */
void bundle_merge(const uint8_t *buf, uint8_t len);

/*
 * Copy out the command row. Returns true if it is PENDING and addressed to
 * this node, so this node must carry it out now.
 */
bool cmd_take_pending(struct mesh_cmd *cmd);

/*
 * The command with this counter was carried out: set its status (DONE or
 * FAILED) so the answer travels back to node 0. Does nothing if node 0 has
 * replaced the command in the meantime.
 */
void cmd_finish(uint8_t counter, uint8_t status);

#endif
