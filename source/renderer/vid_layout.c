#include "vid_playback.h"
#include "vid_renderer.h"
#include "vid_layout.h"
#include "vid_sync.h"
#include "vid_texture.h"
#include "system/util/err_types.h"
#include <math.h>
#include <string.h>

static LightLock layout_lock;
static VidLayout layout[EYE_MAX];

void Vid_layout_init(void)
{
	LightLock_Init(&layout_lock);
	memset(layout, 0, sizeof(layout));
}

void Vid_layout_read(VidLayout out[EYE_MAX])
{
	LightLock_Lock(&layout_lock);
	memcpy(out, layout, sizeof(layout));
	LightLock_Unlock(&layout_lock);
}

bool Renderer_linear_filter(void)
{
	VidLayout snapshot[EYE_MAX];
	Vid_layout_read(snapshot);
	return snapshot[EYE_LEFT].linear;
}

void Vid_video_presentation_wh(Vid_eye eye, uint32_t *out_w, uint32_t *out_h)
{
	uint32_t w = vid_player.video_info[eye].width;
	uint32_t h = vid_player.video_info[eye].height;

	if(w == 0 || h == 0)
	{
		w = vid_player.video_info[eye].codec_width;
		h = vid_player.video_info[eye].codec_height;
	}
	{
		double sw = vid_player.video_info[eye].sar_width;
		double sh = vid_player.video_info[eye].sar_height;
		if(sw <= 0.0)
			sw = 1.0;
		if(sh <= 0.0)
			sh = 1.0;
		*out_w = (uint32_t)llround((double)w * sw);
		*out_h = (uint32_t)llround((double)h * sh);
	}
}

void Renderer_draw_thumbnail(void)
{
	if(Player_phase() == PLAYER_STATE_IDLE || !Vid_textures_lock(0))
		return;
	uint8_t draw = Vid_frame_read_slot(EYE_LEFT);
	uint8_t index = draw ? draw - 1 : VIDEO_BUFFERS - 1;
	Large_image *image = Vid_texture_slot(index, EYE_LEFT);
	const Media_v_info *vi = &vid_player.video_info[EYE_LEFT];
	double zoom = layout[EYE_LEFT].zoom;
	Vid_large_texture_draw(image, layout[EYE_LEFT].x - 36.0, layout[EYE_LEFT].y - 240.0,
	                       image->image_width * vi->sar_width * zoom,
	                       image->image_height * vi->sar_height * zoom);
	Vid_textures_unlock();
}

void Renderer_refresh_layout(void)
{
	VidLayout next[EYE_MAX];
	if(!Vid_textures_lock(UINT64_MAX))
		return;
	VidSettings prefs = Vid_settings_read();
	for(unsigned eye = 0; eye < EYE_MAX; ++eye)
	{
		uint32_t w, h;
		Vid_video_presentation_wh(eye < vid_player.num_of_video_tracks ? eye : EYE_LEFT, &w, &h);
		next[eye] = Vid_display_layout(w, h, vid_player.is_sbs_3d, &prefs);
		for(unsigned i = 0; i < VIDEO_BUFFERS; ++i)
			Vid_large_texture_set_filter(Vid_texture_slot(i, eye), next[eye].linear);
	}
	LightLock_Lock(&layout_lock);
	memcpy(layout, next, sizeof(layout));
	LightLock_Unlock(&layout_lock);
	Vid_textures_unlock();
	Draw_set_refresh_needed(true);
}
