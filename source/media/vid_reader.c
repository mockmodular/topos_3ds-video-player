#include "vid_media.h"
#include "vid_state.h"
#include "vid_playback.h"
#include "vid_pipeline.h"
#include "vid_conveyor.h"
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
		uint32_t raw_event = NONE_REQUEST;
		uint32_t msg_gen = 0, op = NONE_REQUEST;

		result =
		    VidConveyor_receive(VID_READER, &raw_event, NULL, DEF_THREAD_ACTIVE_SLEEP_TIME);
		if(result == DEF_SUCCESS)
		{
			VidConveyor_unpack(raw_event, &msg_gen, &op);
			switch((Vid_command)op)
			{
				case READ_PACKET_THREAD_READ_PACKET_REQUEST:
				{
					if(!VidConveyor_is_gen_current(msg_gen))
					{
						VidConveyor_diag_inc_stale_read();
						break;
					}
					// Do nothing if player state is idle or prepare playing.
					if(Player_phase() == PLAYER_STATE_IDLE ||
					   Player_phase() == PLAYER_STATE_PREPARE_PLAYING)
						break;

					while(true)
					{
						/* Check before reading: never overshoot high water and stop immediately on generation change. */
						if(!VidConveyor_is_gen_current(msg_gen) ||
						   Util_decoder_get_available_packet_num(DEF_VID_DECORDER_SESSION_ID) >=
						       VID_PACKET_HIGH_WATER_MARK ||
						   Util_decoder_io_abort_requested(DEF_VID_DECORDER_SESSION_ID) ||
						   VidConveyor_reader_interrupted())
						{
							if(!VidConveyor_is_gen_current(msg_gen))
								VidConveyor_diag_inc_stale_read();
							VidConveyor_notify(msg_gen, READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION);
							break;
						}
						result = Util_decoder_read_packet(DEF_VID_DECORDER_SESSION_ID);
						if(result == DEF_ERR_END_OF_FILE)
						{
							// Notify we've reached EOF (tagged with this read's seek generation).
							DEF_LOG_RESULT_SMART(
							    result,
							    VidConveyor_notify(msg_gen, READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION),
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
								VidConveyor_notify_control(
								    msg_gen,
								    Util_decoder_io_abort_requested(DEF_VID_DECORDER_SESSION_ID)
								        ? READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION
										: READ_PACKET_THREAD_FAILED_NOTIFICATION);

								break;
							}
						}
					}

					break;
				}

				case READ_PACKET_THREAD_SEEK_REQUEST:
				{
					if(!VidConveyor_is_gen_current(msg_gen))
						break;
					// Do nothing if player state is idle or prepare playing.
					if(Player_phase() == PLAYER_STATE_IDLE ||
					   Player_phase() == PLAYER_STATE_PREPARE_PLAYING)
						break;

					// Video seeks reopen the file. Acknowledge the reader barrier without
					// an expensive throwaway seek in the old context.
					if(Vid_media_info()->num_of_video_tracks > 0)
					{
						VidConveyor_notify_control(msg_gen, READ_PACKET_THREAD_QUIESCED_NOTIFICATION);
						break;
					}
					result = Util_decoder_seek(Vid_seek_plan().demux_ms, MEDIA_SEEK_FLAG_BACKWARD,
					                           DEF_VID_DECORDER_SESSION_ID);
					if(result == DEF_SUCCESS)
						Util_decoder_clear_cache_packet(DEF_VID_DECORDER_SESSION_ID);
					VidConveyor_notify_control(
					    msg_gen,
					    result == DEF_SUCCESS
					        ? READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION
							: READ_PACKET_THREAD_FAILED_NOTIFICATION);

					break;
				}

				case READ_PACKET_THREAD_ABORT_REQUEST:
				{
					Util_decoder_clear_io_abort(DEF_VID_DECORDER_SESSION_ID);

					// Flush the command queue.
					while(true)
					{
						result = VidConveyor_receive(VID_READER, &raw_event, NULL, 0);
						if(result != DEF_SUCCESS)
							break;
					}

					// Notify we've done aborting.
					VidConveyor_notify_control(0u, READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION);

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
