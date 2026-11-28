/*
 * Listen list: which slots this node switches its radio on for.
 *
 *  - A neighbour is a node whose bundle we heard ourselves (not relayed).
 *  - In a normal frame we listen only in our neighbours' slots.
 *  - Every LISTEN_SCAN_FRAMES frames we listen in every slot. Anyone heard
 *    then joins the list, so a node that moved into range is found within
 *    that many frames.
 *  - A neighbour not heard for LISTEN_DROP_MISSES frames in a row leaves the
 *    list: it moved away, or the mesh went quiet.
 *  - Node 0 is the receiver and always listens in every slot.
 *
 * Used only by mesh.c. The public part (mesh_listen_list) is in mesh.h.
 */
#ifndef LISTEN_H
#define LISTEN_H

#include <stdbool.h>
#include <stdint.h>

/* ---- Tunable parameters ---- */

#define LISTEN_SCAN_FRAMES 10 /* listen to everyone once every 10 frames (1.6 s) */
#define LISTEN_DROP_MISSES 5  /* drop a neighbour after 5 frames in a row unheard (0.8 s) */

/* ---- Interface ---- */

/* A valid bundle from sender_id arrived. Called from the radio interrupt. */
void listen_heard(uint8_t sender_id);

/* Should the radio be on for this slot in the current frame? */
bool listen_wanted(uint8_t slot);

/*
 * One frame of ours is over (called at our own slot): update the list from
 * what was heard, and decide whether the next frame is a scan frame.
 */
void listen_frame_end(void);

#endif
