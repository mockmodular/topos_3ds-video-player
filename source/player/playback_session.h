#pragma once
#include "vid_conveyor.h"
#include "vid_media.h"

// Private to the controller thread. The address of audio_bar_pos is watched until close.
typedef struct
{
	Vid_file file;
	bool exact, reader_active, waiting_video, held, wait_for_raw_space;
	uint32_t audio_bar_pos, ram_reserve;
	uint64_t seek_progress_ts, last_buffer_sample;
	double seek_audio_progress, next_audio_ms;
	uint32_t seen_video_progress;
	bool seek_audio_cut_pending;
	uint16_t seek_late_audio_chunks;
	VidSeekPlan plan;
	VidSeekBarrier seek_barrier;
	Vid_audio_decoded_data *pending_audio; // Owned here until the audio queue accepts it.
} PlaybackSession;

// Memory estimates for the active stream.
#define HW_DECODER_RAW_IMAGE_SIZE                                                                              \
	(uint32_t)(Vid_media_info()->video_info[EYE_LEFT].width * Vid_media_info()->video_info[EYE_LEFT].height * 4)
#define SW_DECODER_RAW_IMAGE_SIZE(index)                                                                       \
	(uint32_t)(Vid_media_info()->video_info[index].width * Vid_media_info()->video_info[index].height * 1.5)

// Controller only. The pump borrows the session for one bounded iteration.
void Vid_session_note_progress(void);
void Vid_session_seek_complete(void);
bool Vid_pump_step(PlaybackSession *session);
bool Vid_pump_has_pending_video(void);
void Vid_pump_request_refill(bool *reader_active, bool is_eof);
