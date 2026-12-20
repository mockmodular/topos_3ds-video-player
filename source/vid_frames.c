#include "vid_sync.h"

// One converter publishes, one renderer consumes. Only reset and commit
// contend for the index lock. No frame data is copied across this interface.
static struct {
    LightLock texture_index_lock;
    uint32_t texture_generation;
    uint8_t next_store_index[EYE_MAX], next_draw_index[EYE_MAX];
    double video_buffer_pts[VIDEO_BUFFERS][EYE_MAX];
    bool seek_first_frame_pending;
} frames;

void Vid_frames_init(void)
{
    LightLock_Init(&frames.texture_index_lock);
}

uint32_t Vid_frame_generation(void)
{
    return __atomic_load_n(&frames.texture_generation, __ATOMIC_ACQUIRE);
}

uint8_t Vid_frame_read_slot(uint8_t eye)
{
    return __atomic_load_n(&frames.next_draw_index[eye], __ATOMIC_ACQUIRE);
}

uint8_t Vid_frame_write_slot(uint8_t eye)
{
    return __atomic_load_n(&frames.next_store_index[eye], __ATOMIC_ACQUIRE);
}

void Vid_publish_frame(uint8_t slot, uint8_t eye, double pts, bool stereo)
{
    // Release publishes completed texture writes and both eyes' timestamps.
    uint8_t next = (uint8_t)((slot + 1) % VIDEO_BUFFERS);
    frames.video_buffer_pts[slot][eye] = pts;
    if(stereo)
        frames.video_buffer_pts[slot][EYE_RIGHT] = pts;
    __atomic_store_n(&frames.next_store_index[eye], next, __ATOMIC_RELEASE);
    if(stereo)
        __atomic_store_n(&frames.next_store_index[EYE_RIGHT], next, __ATOMIC_RELEASE);
}

double Vid_front_pts(uint8_t eye)
{
    LightLock_Lock(&frames.texture_index_lock);
    uint8_t read = Vid_frame_read_slot(eye);
    double pts = read == Vid_frame_write_slot(eye) ? -1.0 : frames.video_buffer_pts[read][eye];
    LightLock_Unlock(&frames.texture_index_lock);
    return pts;
}

void Vid_set_preview_pending(bool pending)
{
    __atomic_store_n(&frames.seek_first_frame_pending, pending, __ATOMIC_RELEASE);
}

bool Vid_preview_pending(void)
{
    return __atomic_load_n(&frames.seek_first_frame_pending, __ATOMIC_ACQUIRE);
}

void Vid_reset_texture_queue(bool keep_screen)
{
	LightLock_Lock(&frames.texture_index_lock);
	for(unsigned i = 0; i < EYE_MAX; i++)
	{
		if(!keep_screen)
			__atomic_store_n(&frames.next_draw_index[i], 0, __ATOMIC_RELEASE);
		uint8_t draw = __atomic_load_n(&frames.next_draw_index[i], __ATOMIC_RELAXED);
		__atomic_store_n(&frames.next_store_index[i], draw, __ATOMIC_RELEASE);
		for(unsigned b = 0; b < VIDEO_BUFFERS; b++)
			frames.video_buffer_pts[b][i] = -1.0;
	}
	__atomic_add_fetch(&frames.texture_generation, 1, __ATOMIC_RELEASE);
	LightLock_Unlock(&frames.texture_index_lock);
}

// Draw_frame_ready can block while a seek resets the ring. In that case
// redraw the retained slot and leave the first new picture queued.
bool Vid_commit_texture_draw(uint32_t generation, const uint8_t* released, uint8_t* image)
{
	bool advanced = false;
	LightLock_Lock(&frames.texture_index_lock);
	bool stale = generation != __atomic_load_n(&frames.texture_generation, __ATOMIC_RELAXED);
	for(unsigned i = 0; i < EYE_MAX; i++)
	{
		uint8_t draw = __atomic_load_n(&frames.next_draw_index[i], __ATOMIC_RELAXED);
		if(stale)
			image[i] = draw ? (uint8_t)(draw - 1) : (VIDEO_BUFFERS - 1);
		else if(released[i] != draw)
		{
			__atomic_store_n(&frames.next_draw_index[i], released[i], __ATOMIC_RELEASE);
			advanced = true;
		}
	}
	if(advanced)
		__atomic_store_n(&frames.seek_first_frame_pending, false, __ATOMIC_RELEASE);
	LightLock_Unlock(&frames.texture_index_lock);
	return advanced;
}

uint8_t Vid_texture_depth(uint8_t eye)
{
	uint8_t draw = __atomic_load_n(&frames.next_draw_index[eye], __ATOMIC_ACQUIRE);
	uint8_t store = __atomic_load_n(&frames.next_store_index[eye], __ATOMIC_ACQUIRE);
	return (uint8_t)((VIDEO_BUFFERS + store - draw) % VIDEO_BUFFERS);
}
