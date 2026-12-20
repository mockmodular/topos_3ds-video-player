#include "vid_cmd.h"

#include "system/util/err.h"
#include "system/util/log.h"

#include <inttypes.h>

/* Accessed exclusively on the main thread (Vid_hid enqueue + drain). */
static VidCmd g_vid_cmd_queue[VID_CMD_QUEUE_CAP];
static uint32_t g_vid_cmd_head;
static uint32_t g_vid_cmd_tail;
static uint32_t g_vid_cmd_count;
static uint32_t g_vid_cmd_drop_total;

/* Drop oldest SEEK_BAR_DRAG while queue is full; those are superseded by newer DRAG/COMMIT. */
static void vid_cmd_evict_stale_drags_at_head(void)
{
	while(g_vid_cmd_count >= VID_CMD_QUEUE_CAP
	&& g_vid_cmd_queue[g_vid_cmd_head].id == VID_CMD_SEEK_BAR_DRAG)
	{
		g_vid_cmd_head = (g_vid_cmd_head + 1) % VID_CMD_QUEUE_CAP;
		g_vid_cmd_count--;
	}
}

uint32_t Vid_cmd_init(void)
{
	g_vid_cmd_head = 0;
	g_vid_cmd_tail = 0;
	g_vid_cmd_count = 0;
	g_vid_cmd_drop_total = 0;
	return DEF_SUCCESS;
}

void Vid_cmd_destroy(void)
{
	g_vid_cmd_head = 0;
	g_vid_cmd_tail = 0;
	g_vid_cmd_count = 0;
}

void Vid_cmd_queue_reset(void)
{
	g_vid_cmd_head = 0;
	g_vid_cmd_tail = 0;
	g_vid_cmd_count = 0;
}

bool Vid_cmd_push(VidCmd cmd)
{
	if(cmd.id == VID_CMD_SEEK_BAR_DRAG || cmd.id == VID_CMD_SEEK_BAR_COMMIT)
		vid_cmd_evict_stale_drags_at_head();

	if(g_vid_cmd_count < VID_CMD_QUEUE_CAP)
	{
		g_vid_cmd_queue[g_vid_cmd_tail] = cmd;
		g_vid_cmd_tail = (g_vid_cmd_tail + 1) % VID_CMD_QUEUE_CAP;
		g_vid_cmd_count++;
		return true;
	}

	g_vid_cmd_drop_total++;
	DEF_LOG_FORMAT("Vid_cmd_push: queue full, dropped cmd id=%d (drops=%" PRIu32 ")",
		(int)cmd.id, g_vid_cmd_drop_total);
	return false;
}

bool Vid_cmd_pop(VidCmd *out)
{
	if(!out || g_vid_cmd_count == 0)
		return false;

	*out = g_vid_cmd_queue[g_vid_cmd_head];
	g_vid_cmd_head = (g_vid_cmd_head + 1) % VID_CMD_QUEUE_CAP;
	g_vid_cmd_count--;
	return true;
}
