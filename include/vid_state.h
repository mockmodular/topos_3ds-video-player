#if !defined(DEF_VID_STATE_HPP)
#define DEF_VID_STATE_HPP

#include "vid_subtitle.h"
#include "system/font.h"
#include <stdbool.h>
#include <stdint.h>

#include "system/draw/draw.h"
#include "system/util/decoder.h"
#include "system/util/queue.h"
#include "system/util/str.h"
#include "system/util/sync.h"
#include "system/util/thread_types.h"
#include "system/util/util.h"
#include "vid_panel.h"

//Defines.
#define VIDEO_BUFFERS								(uint8_t)(4)
#define MAX_FILE_NAME_LENGTH						(uint16_t)(256)
#define MAX_PATH_LENGTH								(uint16_t)(8192)

/* 音画同步：按计划翻帧后对「下次翻帧时刻」±DEF_VID_MAIN_LOOP_PERIOD_MS。AV_SYNC_DEADBAND_MS 同 DEF_AV_SYNC_MS。 */
#define DEF_AV_SYNC_MS							(12.0)
/* 与 Vid_main 目标节拍一致时约为一圈；用于相对 nominal 的下次翻帧计划微调，避免重复魔数。 */
#define DEF_VID_MAIN_LOOP_PERIOD_MS				(1000.0 / 60.0)
/* Time from the flip decision in Vid_main until the frame is on the LCD: the
 * main loop is paced by VBlank (C3D_FRAME_SYNCDRAW), so a frame flipped now is
 * shown at the next refresh, about one 60 Hz period later. The A/V sync
 * compares the audio clock at that moment with the frame's PTS. Tune on
 * hardware if a lip-sync test shows a constant offset. */
#define DEF_VID_DISPLAY_LATENCY_MS				(1000.0 / 60.0)
#define DEF_AV_SYNC_DEADBAND_MS					(DEF_AV_SYNC_MS)
#define AV_SYNC_DEADBAND_MS(frametime)			(DEF_AV_SYNC_MS)

#define DELAY_SAMPLES								(uint8_t)(60)

#define AUDIO_OUT_OF_BUFFER_THRESHOLD_MS			(uint32_t)(500)

/* Seek. Playback restarts exactly at the target T = seek_demux_target_ms. With seek_exact this is
 * the time the user chose; otherwise it is moved to the keyframe before it (video files only):
 *  - the demuxer jumps to a keyframe at or before T and decoding starts there;
 *  - video: frames that end before T are decoded but thrown away; the first frame
 *    shown is the one on screen at T (convert thread);
 *  - audio: everything before T is cut off, to the sample (decode + audio threads).
 * Both start at the same media time, so there is no A/V offset after a seek. */
/* Timestamps can be rounded to 1 ms (MKV). */
#define VID_SEEK_POS_TOLERANCE_MS					(1.0)
/* Some containers (TS/MPG always, MP4/AVI with B-frames sometimes) jump to a point whose first
 * decodable frame is already after T. Then jump again, this much earlier. */
#define VID_SEEK_MAX_RETRIES						(uint8_t)(3)
#define VID_SEEK_RETRY_BACKOFF_MS(retry)			((retry) <= 1 ? 1000.0 : ((retry) == 2 ? 4000.0 : 12000.0))
/* Frames without a timestamp to skip at the start of a seek before giving up on precision. */
#define VID_SEEK_MAX_UNKNOWN_FRAMES					(uint8_t)(24)
/* Audio-only files: start decoding a little earlier so that the codec state (MP3 bit
 * reservoir, AAC overlap) is complete at T. The extra audio is cut off. */
#define VID_SEEK_MPEG_PREROLL_MS					(1500.0)
#define VID_SEEK_AUDIO_PREROLL_MS					(100.0)
/* Audio still ending before T after the video already reached it: give up cutting after this many chunks. */
#define VID_SEEK_MAX_LATE_AUDIO_CHUNKS				(uint16_t)(1000)

#define RAM_TO_KEEP_BASE							(uint32_t)(1000 * 1000 * 6)
/* BUFFERING 结束条件：原始帧和待显示纹理的总数 ≥ 此值（与转码线程里「攒够再播」一致）；buffering 进度条也按该值归一化。 */
#define VID_FIXED_RESTART_PLAYBACK_THRESHOLD		(uint16_t)(24)

//#define NUM_OF_THREADS_MIN							(uint8_t)(1)
//#define NUM_OF_THREADS_MAX							(uint8_t)(8)
/* O3DS uses 3 slice-decoding threads, the same as N3DS fake-O3DS mode, which is the measured design
 * (MPEG-2 800x240 SBS 24fps). MPEG-2 slice threading creates thread_count - 1 FFmpeg workers; the
 * caller (Vid_decode_video_thread) is on C1, and the O3DS worker rotation starts at C1, so the layout is
 * C1 = caller + 1 worker, C0 = 1 worker. With 2 threads, both decoding threads ended up on C1. */
#define NUM_OF_THREADS_O3DS							(uint8_t)(3)
#define NUM_OF_THREADS_N3DS							(uint8_t)(3)
#define NUM_OF_THREADS_MIN							NUM_OF_THREADS_O3DS
#define NUM_OF_THREADS_MAX							NUM_OF_THREADS_N3DS

#define SETTINGS_ELEMENTS_V0						(uint8_t)(7)
#define SETTINGS_ELEMENTS_V1						(uint8_t)(9)
#define SETTINGS_ELEMENTS_V2						(uint8_t)(12)
#define SETTINGS_ELEMENTS_V3						(uint8_t)(13)
#define SETTINGS_ELEMENTS_V4						(uint8_t)(16)
#define SETTINGS_ELEMENTS_V5						(uint8_t)(17)
#define SETTINGS_ELEMENTS_V6						(uint8_t)(18)
#define SETTINGS_ELEMENTS_V7						(uint8_t)(16)
#define SETTINGS_ELEMENTS_V8						(uint8_t)(17)
#define SETTINGS_ELEMENTS_V9						(uint8_t)(20)
#define SETTINGS_ELEMENTS_V10						(uint8_t)(21)
#define SETTINGS_ELEMENTS_V11						(uint8_t)(22)
#define SETTINGS_ELEMENTS_V12						(uint8_t)(23)
#define SETTINGS_ELEMENTS_V13						(uint8_t)(24)
#define SETTINGS_ELEMENTS_V14						(uint8_t)(27)
#define SETTINGS_ELEMENTS_V15						(uint8_t)(28)
#define SETTINGS_ELEMENTS_V16						(uint8_t)(29)
#define SETTINGS_ELEMENTS_V17						(uint8_t)(30)
#define SETTINGS_ELEMENTS_V18						(uint8_t)(35)
#define SETTINGS_ELEMENTS_V19						(uint8_t)(36)
#define SETTINGS_ELEMENTS_V20						(uint8_t)(38)
#define SETTINGS_ELEMENTS_V21						(uint8_t)(39)
#define SETTINGS_ELEMENTS_V22						(uint8_t)(40)
#define SETTINGS_ELEMENTS_NEWEST					(uint8_t)(SETTINGS_ELEMENTS_V22)

/* File browser top level: TF root vs sdmc:/movies（若不存在则尝试旧名 sdmc:/movie）。 */
#define VID_FS_BROWSER_ROOT_MOVIE					(uint8_t)(0)
#define VID_FS_BROWSER_ROOT_TF						(uint8_t)(1)

/* Dav1d / frame-worker: registered decode job handles (see frame_worker_thread_* in vid_worker.c). */
#define DEBUG_GRAPH_TEMP_ELEMENTS					(uint16_t)(32)

#define QUEUE_OP_TIMEOUT_US							(uint64_t)(DEF_UTIL_MS_TO_US(100))

/** Texture filter mode (vid_settings.txt <20>; <0> remains legacy “not nearest” for old parsers). */
#define VID_TEX_FILTER_BILINEAR						((uint8_t)0)
#define VID_TEX_FILTER_NEAREST						((uint8_t)1)
#define VID_TEX_FILTER_AUTO							((uint8_t)2)

/** Top-screen scale: pixel-perfect 1:1 (2D + size rules) vs aspect fit (default). <21> in vid_settings.txt */
#define VID_SCALE_PIXEL_PERFECT						((uint8_t)0)
#define VID_SCALE_FIT								((uint8_t)1)

#define TOP_SCREEN_WIDTH							(uint16_t)(400)
#define TOP_SCREEN_HEIGHT							(uint16_t)(240)
/** 上屏 `Vid_fit_to_screen` 用定数；底屏亮/息见 `Sem_config.is_bottom_lcd_on`。 */
#define VID_PLAYER_TOP_FIT_W						TOP_SCREEN_WIDTH
#define VID_PLAYER_TOP_FIT_H						TOP_SCREEN_HEIGHT
#define ENTER_FULL_SCREEN_TRANSITION_PERIOD			(uint16_t)(180)

/* Compressed packets (audio/video combined), not decoded frames. */
#define VID_PACKET_LOW_WATER_MARK  64u
#define VID_PACKET_HIGH_WATER_MARK 128u
#if VID_PACKET_LOW_WATER_MARK >= VID_PACKET_HIGH_WATER_MARK
#error Invalid packet refill watermarks
#endif

//Typedefs.
typedef enum
{
	NONE_REQUEST,

	DECODE_THREAD_PLAY_REQUEST,
	DECODE_THREAD_PAUSE_REQUEST,
	DECODE_THREAD_RESUME_REQUEST,
	DECODE_THREAD_SEEK_REQUEST,
	DECODE_THREAD_PLAY_NEXT_REQUEST,
	DECODE_THREAD_ABORT_REQUEST,
	DECODE_THREAD_SHUTDOWN_REQUEST,
	DECODE_THREAD_INCREASE_KEEP_RAM_REQUEST,

	READ_PACKET_THREAD_READ_PACKET_REQUEST,
	READ_PACKET_THREAD_SEEK_REQUEST,
	READ_PACKET_THREAD_ABORT_REQUEST,

	DECODE_VIDEO_THREAD_DECODE_REQUEST,
	DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST,
	DECODE_VIDEO_THREAD_ABORT_REQUEST,

	CONVERT_THREAD_CONVERT_REQUEST,
	CONVERT_THREAD_CLEAR_CACHE_REQUEST,
	CONVERT_THREAD_ABORT_REQUEST,

	AUDIO_DECODE_THREAD_DECODE_REQUEST,
	AUDIO_DECODE_THREAD_SEEK_REQUEST,
	AUDIO_DECODE_THREAD_ABORT_REQUEST,
	AUDIO_DECODE_THREAD_SHUTDOWN_REQUEST,

	/* End of stream: pull the frames the software decoder still holds (B-frame delay). */
	DECODE_VIDEO_THREAD_DRAIN_REQUEST,

	MAX_REQUEST = UINT32_MAX,
} Vid_command;

#define VID_DRAIN_NONE								(uint8_t)(0)
#define VID_DRAIN_REQUESTED							(uint8_t)(1)
#define VID_DRAIN_DONE								(uint8_t)(2)

typedef enum
{
	NONE_NOTIFICATION,

	DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION,

	READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION,
	READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION,
	READ_PACKET_THREAD_QUIESCED_NOTIFICATION, //Video seek: reader is idle, position only after reopen.
	READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION,
	READ_PACKET_THREAD_FAILED_NOTIFICATION,
	READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION,

	DECODE_VIDEO_THREAD_FINISHED_COPYING_PACKET_NOTIFICATION,
	DECODE_VIDEO_THREAD_FINISHED_ABORTING_NOTIFICATION,
	DECODE_VIDEO_THREAD_OUTPUT_FAILED_NOTIFICATION,

	CONVERT_THREAD_OUT_OF_BUFFER_NOTIFICATION,
	CONVERT_THREAD_FINISHED_BUFFERING_NOTIFICATION,
	CONVERT_THREAD_FINISHED_CLEARING_CACHE,
	CONVERT_THREAD_FINISHED_ABORTING_NOTIFICATION,

	AUDIO_DECODE_THREAD_FINISHED_SEEKING_NOTIFICATION,
	AUDIO_DECODE_THREAD_FINISHED_ABORTING_NOTIFICATION,

	/* Precise seek: the frame to be shown at the target is ready in a texture slot. */
	CONVERT_THREAD_SEEK_TARGET_REACHED_NOTIFICATION,
	/* Precise seek: decoding started after the target, jump again to an earlier point. */
	CONVERT_THREAD_SEEK_TARGET_MISSED_NOTIFICATION,

	MAX_NOTIFICATION = UINT32_MAX,
} Vid_notification;

typedef enum
{
	PLAYER_STATE_IDLE,
	PLAYER_STATE_PREPARE_PLAYING,
	PLAYER_STATE_PLAYING,
	PLAYER_STATE_PAUSE,
	PLAYER_STATE_BUFFERING,
	PLAYER_STATE_PREPARE_SEEKING,
	PLAYER_STATE_SEEKING,
} Vid_player_main_state;

typedef enum
{
	PLAYER_SUB_STATE_NONE					= 0,
	PLAYER_SUB_STATE_HW_DECODING			= (1 << 0),
	PLAYER_SUB_STATE_HW_CONVERSION			= (1 << 1),
	PLAYER_SUB_STATE_RESUME_LATER			= (1 << 3),
	/** 视频 seek 波已结束，正处于「为恢复播放而 BUFFERING」；叠新 seek 时可跳过余下缓冲直接开下一波 demux。 */
	PLAYER_SUB_STATE_POST_SEEK_BUFFERING		= (1 << 5),
} Vid_player_sub_state;

/* Keep the MVD and Y2R flags at natural EOF so seeking can reopen the same pipeline.
 * Clear transient flags such as RESUME_LATER. */
#define PLAYER_SUB_STATE_PERSIST_AFTER_NATURAL_EOF_MASK \
	(PLAYER_SUB_STATE_HW_DECODING | PLAYER_SUB_STATE_HW_CONVERSION)

typedef enum
{
	SCREEN_POS_TOP_LEFT,
	SCREEN_POS_TOP_RIGHT,
	SCREEN_POS_BOTTOM,

	SCREEN_POS_MAX,
} Vid_screen_pos;

typedef enum
{
	EYE_LEFT,
	EYE_RIGHT,

	EYE_MAX,
} Vid_eye;

typedef struct
{
	uint32_t image_width;
	uint32_t image_height;
	uint16_t num_of_images;
	Draw_image_data* images;
} Large_image;

typedef struct
{
	char name[MAX_FILE_NAME_LENGTH];
	char directory[MAX_PATH_LENGTH];
	uint32_t index;
	bool request_player_panel_on_ok;
} Vid_file;

typedef struct
{
	bool is_key_frame;
	uint8_t packet_index;
} Vid_video_packet_data;

typedef struct
{
	uint8_t* audio;
	uint32_t audio_samples;
	double pos;
	double start_pos;	/* Drop the samples before this time (ms); negative = keep all. */
	uint8_t packet_index;
} Vid_audio_decoded_data;

typedef struct
{
	//Global.
	bool inited;
	bool main_run;
	bool thread_run;
	bool thread_suspend;
	Str_data status;

	//Settings (can be changed while playing videos).
	bool auto_dim_5s;
	uint8_t fs_browser_root_mode;	/* VID_FS_BROWSER_ROOT_MOVIE or VID_FS_BROWSER_ROOT_TF */
	bool    osd;			/* true = full bottom-screen info (codec/cpu/fps/thumb…); false = progress+time+seek+chrome buttons only */
	uint8_t texture_filter_mode;	/* VID_TEX_FILTER_BILINEAR / NEAREST / AUTO */
	uint8_t video_scale_mode;		/* VID_SCALE_PIXEL_PERFECT / VID_SCALE_FIT */
	uint8_t seek_duration;
	VidSubPrefs subtitles;
	uint8_t font_choice;
	bool sarasa;            /* Font source, independent of the saved system region. */
	uint8_t skin;				/* VID_SKIN_*, vid_skin.h */
	uint8_t pad_turn;			/* VID_TURN_*, vid_skin.h */
	bool seek_exact;			/* true = start exactly at the chosen time; false (default) = at the keyframe before it. */
	uint16_t volume;			/* NDSP output volume, 0–100; queued PCM remains unscaled. */
	uint8_t audio_track;		/* Preferred audio index, 0–3; applied on the next explicit file open. */

	//Settings (can NOT be changed while playing videos).
	bool disable_audio;
	bool disable_video;
	bool use_hw_decoding;
	uint8_t use_hw_color_conversion;	//VID_HW_CONV_CPU/Y2R_X2/NEON_Y2R
	/** Advance 菜单 HW 选项：已载入文件时只写 pending，下次打开/解码 open 时再拷入上面两字段。 */
	bool use_hw_decoding_pending;
	uint8_t use_hw_color_conversion_pending;
	bool use_multi_threaded_decoding;
	bool is_sbs_3d;
	bool sbs_swap_eyes;

	//Other settings (user doesn't have permission to change).
	uint8_t num_of_threads;
	uint32_t ram_to_keep_base;
	Media_thread_type thread_mode;

	/* 100 ms housekeeping (buffer %, seek bar); not decode-time graphs. */
	uint64_t previous_ts;
	const void* frame_list[DEBUG_GRAPH_TEMP_ELEMENTS];

	//A/V desync management.
	uint64_t wait_threshold_exceeded_ts[EYE_MAX];
	uint64_t last_video_frame_updated_ts[EYE_MAX];
	double video_delay_ms[EYE_MAX][DELAY_SAMPLES];
	double video_delay_avg_ms[EYE_MAX];

	//Player.
	Vid_player_main_state state;
	Vid_player_sub_state sub_state;
	/** 用户播控意图：true=希望内容处于暂停（左下角显示 play）；seek/缓冲内层扬声器暂停不改此位。 */
	bool user_playback_paused;
	Vid_file file;

	//Media.
	bool is_eof;
	double media_duration;
	double media_current_pos;
	double seek_pos_cache;
	double seek_pos;
	/* 一次 seek 波：入队时冻结的目标(ms)；demux/完成判定用 seek_demux_target_ms，避免 seek 进行中 UI 改写 seek_pos。 */
	double seek_queued_pos_ms;
	double seek_demux_target_ms;
	/* Where the demuxer jumps to (ms): the target, or earlier (audio preroll, retry). */
	double seek_demux_pos_ms;
	uint8_t seek_retry_count;
	/* Convert -> decode: progress during long keyframe preroll, never a guessed position. */
	uint32_t seek_video_progress;
	/* A seek has finished and its first frame is not on screen yet. The draw thread shows it
	 * even if playback is paused, so that the picture matches the new position. */
	bool seek_first_frame_pending;
	bool seek_request_deferred;
	/* true=尚不允许 seek。入队打开前置 true；初始化完成后，H.264 硬解等首帧进入显示管线时置 false，其他视频和音频立即置 false。 */
	bool playback_not_started;
	/* 当前这波 seek 在解码线程「开始执行」的时刻(osGetTime ms)；合并的 deferred 须晚于该时刻 +100ms 才入队。0 表示未起算。 */
	uint64_t seek_exec_epoch_start_ms;

	/* 文件列表连续打开：合并为一条 PLAY，仅保留最后一次 malloc 的 Vid_file（解码线程取走）。 */
	Vid_file *play_request_pending;
	Sync_data play_request_pending_lock;

	//Video.
	uint8_t num_of_video_tracks;
	double next_vfps_update;
	double buffer_progress;
	// Reset and draw publication must agree on the same playback/seek cycle.
	LightLock texture_index_lock;
	uint32_t texture_generation;
	uint8_t next_store_index[EYE_MAX];
	uint8_t next_draw_index[EYE_MAX];
	/* Convert thread: true from just before it takes a decoded frame until that
	 * frame is published to a texture slot (or dropped). Lets the end-of-playback
	 * check see a frame that is neither a raw image nor a texture yet. */
	volatile bool convert_frame_in_flight;
	/* End-of-stream decoder drain (software decoding): VID_DRAIN_* below.
	 * Decode thread: NONE -> REQUESTED, and back to NONE on play/seek/abort.
	 * Video decode thread: REQUESTED -> DONE (compare-and-swap, so a reset wins). */
	volatile uint8_t video_drain_state;
	uint16_t vps[EYE_MAX];
	uint16_t vps_cache[EYE_MAX];
	double next_frame_update_time[EYE_MAX];
	double video_frametime[EYE_MAX];
	double video_x_offset[EYE_MAX];
	double video_y_offset[EYE_MAX];
	double video_zoom[EYE_MAX];
	double video_current_pos[EYE_MAX];
	/* Decoder PTS (ms) for each ring slot / eye; -1 = unknown (use legacy A/V estimate). */
	double video_buffer_pts[VIDEO_BUFFERS][EYE_MAX];
	Media_v_info video_info[EYE_MAX];
	Large_image large_image[VIDEO_BUFFERS][EYE_MAX];
	/* SBS eye textures are allocated for this session. This used to be a
	 * never-read linear buffer of (codec_width/2)*codec_height*4 bytes kept only
	 * as a non-NULL flag (~375 KB at 800x240, ~4 MB for 1920x1080 SBS). */
	bool sbs_textures_ready;

	//Audio.
	uint8_t num_of_audio_tracks;
	uint8_t active_audio_track;	/* Fixed for this playback session, including decoder reopen on seek. */
	double audio_current_pos;
	double last_decoded_audio_pos;	/* END time (ms) of the audio queued to NDSP so far. */
	/* Decode thread: set before a SEEK / ABORT request. The audio thread then stops waiting for
	 * speaker space and drops its data; it clears the flag when it handles the request. */
	volatile bool audio_flush_requested;
	/* Decoded audio chunks handed to the audio thread and not yet in the speaker queue (atomic). */
	uint32_t audio_chunks_in_flight;
	Media_a_info audio_info[DEF_DECODER_MAX_AUDIO_TRACKS];

	//UI.
	bool is_waiting_home_menu;
	bool is_setting_volume;
	bool is_setting_seek_duration;
	bool must_resume_after_home_menu;

	//Buttons (底屏进度条命中区；R/L 肩键菜单已移除)。
	Draw_image_data seek_bar;

	//Panel UI (new three-panel system).
	Vid_panel panel;

	//Threads and queues.
	Thread decode_thread;
	Queue_data decode_thread_command_queue;
	Queue_data decode_thread_notification_queue;

	Thread decode_video_thread;
	Queue_data decode_video_thread_command_queue;

	Thread convert_thread;
	Queue_data convert_thread_command_queue;
	LightEvent convert_wakeup_event; // Texture space or a control command is available.

	Thread read_packet_thread;
	Queue_data read_packet_thread_command_queue;

	Thread audio_decode_thread;
	Queue_data audio_decode_thread_command_queue;

	Thread init_thread;
	Thread exit_thread;

	//Mutexs.
	Sync_data texture_init_free_lock;
	Sync_data delay_update_lock;
} Vid_player;

//Globals (defined in video_player.c).
extern Vid_player vid_player;

#endif //!defined(DEF_VID_STATE_HPP)
