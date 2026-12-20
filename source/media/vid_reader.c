#include "vid_state.h"
#include "vid_playback.h"
#include "vid_pipeline.h"
#include "video_player.h"
#include "system/util/decoder_demux.h"
#include "vid_decode.h"

#include <math.h>
#include <inttypes.h>
#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include <time.h>

#include <3ds/os.h>

#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/sync.h"
void Vid_read_packet_thread(void *arg)
{
	(void)arg;
	DEF_LOG_STRING("Thread started.");
	uint32_t result = DEF_ERR_OTHER;

	while(Vid_pipeline_running())
	{
		Vid_command event = NONE_REQUEST;

		result =
		    Util_queue_get(Vid_channel(VID_READER), (uint32_t *)&event, NULL, DEF_THREAD_ACTIVE_SLEEP_TIME);
		if(result == DEF_SUCCESS)
		{
			switch(event)
			{
				case READ_PACKET_THREAD_READ_PACKET_REQUEST:
				{
					// Do nothing if player state is idle or prepare playing.
					if(Player_phase() == PLAYER_STATE_IDLE ||
					   Player_phase() == PLAYER_STATE_PREPARE_PLAYING)
						break;

					while(true)
					{
						/* Check before reading: never overshoot high water. */
						if(Util_decoder_get_available_packet_num(DEF_VID_DECORDER_SESSION_ID) >=
						       VID_PACKET_HIGH_WATER_MARK ||
						   Util_decoder_io_abort_requested(DEF_VID_DECORDER_SESSION_ID) ||
						   Util_queue_check_event_exist(Vid_channel(VID_READER),
						                                READ_PACKET_THREAD_SEEK_REQUEST) ||
						   Util_queue_check_event_exist(Vid_channel(VID_READER),
						                                READ_PACKET_THREAD_ABORT_REQUEST))
						{
							Util_queue_add(Vid_channel(VID_NOTICES),
							               READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION, NULL,
							               QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_NONE);
							break;
						}
						result = Util_decoder_read_packet(DEF_VID_DECORDER_SESSION_ID);
						if(result == DEF_ERR_END_OF_FILE)
						{
							// Notify we've reached EOF.
							DEF_LOG_RESULT_SMART(
							    result,
							    Util_queue_add(Vid_channel(VID_NOTICES),
								               READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION, NULL,
								               QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_NONE),
							    (result == DEF_SUCCESS), result);

							break;
						}
						else if(result != DEF_SUCCESS)
						{
							if(result == DEF_ERR_TRY_AGAIN)
							{
								// Wait and try again.
								Util_sleep(4000);
							}
							else
							{
								DEF_LOG_RESULT(Util_decoder_read_packet, false, result);
								Vid_queue_add_control(
								    Vid_channel(VID_NOTICES),
								    Util_decoder_io_abort_requested(DEF_VID_DECORDER_SESSION_ID)
								        ? READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION
										: READ_PACKET_THREAD_FAILED_NOTIFICATION,
								    QUEUE_OPTION_NONE);

								break;
							}
						}
					}

					break;
				}

				case READ_PACKET_THREAD_SEEK_REQUEST:
				{
					// Do nothing if player state is idle or prepare playing.
					if(Player_phase() == PLAYER_STATE_IDLE ||
					   Player_phase() == PLAYER_STATE_PREPARE_PLAYING)
						break;

					// Video seeks reopen the file. Acknowledge the reader barrier without
					// an expensive throwaway seek in the old context.
					if(vid_player.num_of_video_tracks > 0)
					{
						Vid_queue_add_control(Vid_channel(VID_NOTICES),
						                      READ_PACKET_THREAD_QUIESCED_NOTIFICATION, QUEUE_OPTION_NONE);
						break;
					}
					result = Util_decoder_seek(vid_player.seek_demux_pos_ms, MEDIA_SEEK_FLAG_BACKWARD,
					                           DEF_VID_DECORDER_SESSION_ID);
					if(result == DEF_SUCCESS)
						Util_decoder_clear_cache_packet(DEF_VID_DECORDER_SESSION_ID);
					Vid_queue_add_control(Vid_channel(VID_NOTICES),
					                      result == DEF_SUCCESS
					                          ? READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION
											  : READ_PACKET_THREAD_FAILED_NOTIFICATION,
					                      QUEUE_OPTION_NONE);

					break;
				}

				case READ_PACKET_THREAD_ABORT_REQUEST:
				{
					Util_decoder_clear_io_abort(DEF_VID_DECORDER_SESSION_ID);

					// Flush the command queue.
					while(true)
					{
						result = Util_queue_get(Vid_channel(VID_READER), (uint32_t *)&event, NULL, 0);
						if(result != DEF_SUCCESS)
							break;
					}

					// Notify we've done aborting.
					Vid_queue_add_control(Vid_channel(VID_NOTICES),
					                      READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION, QUEUE_OPTION_NONE);

					break;
				}

				default:
					break;
			}
		}
	}

	DEF_LOG_STRING("Thread exit.");
	threadExit(0);
}

/* Convert one decoded chunk and queue it to the speaker. */
