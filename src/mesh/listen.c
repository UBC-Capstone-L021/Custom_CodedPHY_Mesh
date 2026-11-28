/* Listen list: which slots this node switches its radio on for. The design is in listen.h. */

#include <zephyr/kernel.h>

#include "listen.h"
#include "mesh.h"

/* Bit n set = we heard node n's own bundle since our last slot. Set in the radio interrupt. */
static uint16_t heard_bm;

/* Bit n set = node n is a neighbour: we listen in its slot. Mesh thread only. */
static uint16_t neighbours_bm;

/* Frames in a row each neighbour has gone unheard. Mesh thread only. */
static uint8_t misses[NODE_MAX_NODES];

/* The first frame after boot is a scan frame, so neighbours are found at once. */
static bool scanning = true;
static uint8_t frames_since_scan;

void listen_heard(uint8_t sender_id)
{
	heard_bm |= (uint16_t)(1u) << sender_id;
}

bool listen_wanted(uint8_t slot)
{
	if (node_id_get() == 0 || scanning)
	{
		return true;
	}

	return neighbours_bm & (uint16_t)(1u) << slot;
}

void listen_frame_end(void)
{
	unsigned int key;
	uint16_t heard;

	key = irq_lock();
	heard = heard_bm;
	heard_bm = 0;
	irq_unlock(key);

	for (int i = 0; i < NODE_MAX_NODES; ++i)
	{
		uint16_t bit = (uint16_t)(1u) << i;

		if (heard & bit)
		{
			neighbours_bm |= bit; // New neighbour, or one still in range
			misses[i] = 0;
		}
		else if ((neighbours_bm & bit) && ++misses[i] >= LISTEN_DROP_MISSES)
		{
			neighbours_bm &= ~bit; // Gone: stop listening until a scan hears it again
			misses[i] = 0;
		}
	}

	// Every LISTEN_SCAN_FRAMES frames, the next frame listens to everyone
	frames_since_scan++;
	scanning = frames_since_scan >= LISTEN_SCAN_FRAMES;
	if (scanning)
	{
		frames_since_scan = 0;
	}
}

uint16_t mesh_listen_list(void)
{
	return neighbours_bm;
}
