#pragma once
#include "vid_seek_engine.h"

// Controller and renderer only. Readiness belongs to one playback session.
void VidSeekEngine_init(void);
void VidSeekEngine_reset(void);
bool VidSeekEngine_take(double *target);
bool VidSeekEngine_take_pending(double *target);
void VidSeekEngine_retry(void);
bool VidSeekEngine_started(void);
void VidSeekEngine_mark_playback_started(uint32_t session);
void VidSeekEngine_mark_playback_not_started(void);
