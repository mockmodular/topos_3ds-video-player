#include "vid_playback.h"
#include "vid_renderer.h"
#include "vid_layout.h"
#include "vid_sync.h"
#include "vid_texture.h"
#include "system/util/err_types.h"
#include <math.h>
#include <string.h>

static LightLock layout_lock;
static VidPresentation display;
static VidLayout layout[EYE_MAX];

void Vid_layout_init(void)
{
	LightLock_Init(&layout_lock);
	display = (VidPresentation){0};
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

void Vid_video_presentation_wh(const Media_v_info *info, uint32_t *out_w, uint32_t *out_h)
{
	uint32_t w = info->width;
	uint32_t h = info->height;

	if(w == 0 || h == 0)
	{
		w = info->codec_width;
		h = info->codec_height;
	}
	{
		double sw = info->sar_width;
		double sh = info->sar_height;
		if(sw <= 0.0)
			sw = 1.0;
		if(sh <= 0.0)
			sh = 1.0;
		*out_w = (uint32_t)llround((double)w * sw);
		*out_h = (uint32_t)llround((double)h * sh);
	}
}

void Vid_display_publish(uint8_t tracks, bool sbs, const Media_v_info *video, const double *frame_ms)
{
	if(tracks > EYE_MAX) return;
	VidPresentation next = { .tracks = tracks, .sbs = sbs };
	for(unsigned i = 0; i < tracks; ++i)
	{
		next.frame_ms[i] = frame_ms[i];
		next.sar_w[i] = video[i].sar_width;
		next.sar_h[i] = video[i].sar_height;
		Vid_video_presentation_wh(&video[i], &next.width[i], &next.height[i]);
	}
	LightLock_Lock(&layout_lock);
	next.revision = display.revision + 1;
	display = next;
	LightLock_Unlock(&layout_lock);
}

VidPresentation Vid_presentation(void)
{
	LightLock_Lock(&layout_lock);
	VidPresentation snapshot = display;
	LightLock_Unlock(&layout_lock);
	return snapshot;
}

void Renderer_draw_thumbnail(void)
{
	if(Player_phase() == PLAYER_STATE_IDLE || !Vid_textures_lock(0))
		return;
	VidLayout snap[EYE_MAX];
	Vid_layout_read(snap);
	uint8_t draw = Vid_frame_read_slot(EYE_LEFT);
	uint8_t index = draw ? draw - 1 : VIDEO_BUFFERS - 1;
	Large_image *image = Vid_texture_slot(index, EYE_LEFT);
	VidPresentation view = Vid_presentation();
	double sw = view.sar_w[EYE_LEFT] > 0.0 ? view.sar_w[EYE_LEFT] : 1.0;
	double sh = view.sar_h[EYE_LEFT] > 0.0 ? view.sar_h[EYE_LEFT] : 1.0;
	double zoom = snap[EYE_LEFT].zoom;
	Vid_large_texture_draw(image, snap[EYE_LEFT].x - 36.0, snap[EYE_LEFT].y - 240.0,
	                       image->image_width * sw * zoom,
	                       image->image_height * sh * zoom);
	Vid_textures_unlock();
}

void Renderer_refresh_layout(void)
{
	VidLayout next[EYE_MAX];
	if(!Vid_textures_lock(UINT64_MAX))
		return;
	VidSettings prefs = Vid_settings_read();
	VidPresentation view = Vid_presentation();
	for(unsigned eye = 0; eye < EYE_MAX; ++eye)
	{
		unsigned src = eye < view.tracks ? eye : EYE_LEFT;
		next[eye] = Vid_display_layout(view.width[src], view.height[src], view.sbs, &prefs);
		for(unsigned i = 0; i < VIDEO_BUFFERS; ++i)
			Vid_large_texture_set_filter(Vid_texture_slot(i, eye), next[eye].linear);
	}
	LightLock_Lock(&layout_lock);
	memcpy(layout, next, sizeof(layout));
	LightLock_Unlock(&layout_lock);
	Vid_textures_unlock();
	Draw_set_refresh_needed(true);
}
