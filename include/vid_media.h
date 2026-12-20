#pragma once
#include "vid_state.h"

// Controller thread only. Reopen preserves track selection and texture allocations.
bool Vid_media_open(const Vid_file *file);
bool Vid_media_reopen(const Vid_file *file);
void Vid_media_close(void);
void Vid_media_reset(void);
