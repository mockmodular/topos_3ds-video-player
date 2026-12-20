#include "vid_conveyor.h"
#include "vid_media.h"
#include "vid_playback.h"
#include "vid_worker.h"
#include "vid_sync.h"
#include "video_player.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>

void Vid_decode_video_thread(void* arg)
{
	(void)arg;
	DEF_LOG_STRING("Thread started.");
	uint32_t result = DEF_ERR_OTHER;

	while (Vid_pipeline_running())
	{
		void* message = NULL;
		uint32_t raw_event = NONE_REQUEST;
		uint32_t msg_gen = 0, op = NONE_REQUEST;

		result = VidConveyor_receive(VID_VIDEO, &raw_event, &message, DEF_THREAD_ACTIVE_SLEEP_TIME);
		if(result == DEF_SUCCESS)
		{
			VidConveyor_unpack(raw_event, &msg_gen, &op);
			switch ((Vid_command)op)
			{
				case DECODE_VIDEO_THREAD_DECODE_REQUEST:
				{
					uint8_t packet_index = 0;
					uint32_t pkt_gen = msg_gen;
					Vid_video_packet_data* packet_info = (Vid_video_packet_data*)message;

					//Do nothing if player state is idle or prepare playing or message is NULL.
					if(Player_phase() == PLAYER_STATE_IDLE || Player_phase() == PLAYER_STATE_PREPARE_PLAYING || !packet_info)
					{
						free(packet_info);
						break;
					}

					packet_index = packet_info->packet_index;
					if(packet_info->seek_gen)
						pkt_gen = packet_info->seek_gen;

					free(packet_info);
					packet_info = NULL;

					/* Drop stale packets from superseded seek generations without wasting decode time. */
					if(!VidConveyor_is_gen_current(pkt_gen))
					{
						Util_decoder_skip_video_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);
						VidConveyor_diag_inc_stale_video();
						VidConveyor_notify_control(pkt_gen, DECODE_VIDEO_THREAD_FINISHED_COPYING_PACKET_NOTIFICATION);
						break;
					}

					{
						/* Keep the prepare result: the notification below used to overwrite it,
						 * so a failed prepare still went on to decode. */
						uint32_t ready_result = Util_decoder_ready_video_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);

						/* Failed (DEF_ERR_TRY_AGAIN is not a failure, see below): drop the packet BEFORE the
						 * notification. After it the decode thread may already have put the next packet
						 * in the same place, and that one would be dropped instead. */
						if(ready_result != DEF_SUCCESS && ready_result != DEF_ERR_TRY_AGAIN)
							Util_decoder_skip_video_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);

						//Notify we've done copying packet to video decoder buffer
						//so that decode thread can read the next packet.
						//(The decode thread waits for this whether or not the prepare worked,
						//so a full queue is retried instead of dropping it.)
						VidConveyor_notify_control(pkt_gen, DECODE_VIDEO_THREAD_FINISHED_COPYING_PACKET_NOTIFICATION);

						/* DEF_ERR_TRY_AGAIN: a previous packet is still in the decoder (or nothing is
						 * cached); decoding below handles both. Any other failure: nothing to decode. */
						if(ready_result != DEF_SUCCESS && ready_result != DEF_ERR_TRY_AGAIN)
							result = ready_result;
						else
							result = DEF_SUCCESS;

						if(result == DEF_SUCCESS)
						{
							while(VidConveyor_is_gen_current(pkt_gen))
							{

								if(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING)
									result = Util_decoder_mvd_decode(DEF_VID_DECORDER_SESSION_ID);
								else
									result = Util_decoder_video_decode(packet_index, DEF_VID_DECORDER_SESSION_ID);

								if(result == DEF_ERR_DECODER_TRY_AGAIN || result == DEF_ERR_DECODER_TRY_AGAIN_NO_OUTPUT
								|| result == DEF_ERR_TRY_AGAIN)
								{
									if(result == DEF_ERR_DECODER_TRY_AGAIN)//Got a frame.
									{
										Vid_wake_converter();

									}
									else if(result == DEF_ERR_TRY_AGAIN)//Buffer is full.
									{
										if(!VidConveyor_wait_video_space(pkt_gen, VID_RAW_SPACE_TIMEOUT_US))
											break;
									}

									continue;
								}
								else
									break;
							}

							if(result == DEF_SUCCESS)
							{
								//A decoded frame is ready: wake the convert thread instead of letting it poll.
								Vid_wake_converter();

							}
							else if(result != DEF_ERR_NEED_MORE_INPUT)
							{
								if(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING)
									DEF_LOG_RESULT(Util_decoder_mvd_decode, false, result);
								else
									DEF_LOG_RESULT(Util_decoder_video_decode, false, result);
							}
						}
						else
							DEF_LOG_RESULT(Util_decoder_ready_video_packet, false, ready_result);

						if(result == DEF_ERR_MVD_OUTPUT_FAILED)
							VidConveyor_notify_control(pkt_gen,
								DECODE_VIDEO_THREAD_OUTPUT_FAILED_NOTIFICATION);
						else if(result == DEF_ERR_OUT_OF_MEMORY || result == DEF_ERR_OUT_OF_LINEAR_MEMORY)
						{
							//Request to increase amount of RAM to keep.
							VidConveyor_command(DECODE_THREAD_INCREASE_KEEP_RAM_REQUEST, Vid_session_id());
						}
					}

					break;
				}

				case DECODE_VIDEO_THREAD_DRAIN_REQUEST:
				{
					if(!VidConveyor_is_gen_current(msg_gen))
						break;

					/* End of stream: every decode request was queued before this one, so reaching it means
					 * the last packet has been decoded (software and hardware decoding).
					 * Software decoding: also pull the frames the codec still holds back for
					 * B-frame reordering (MPEG-2: 1, H.264: up to 2). */
					if(Player_phase() != PLAYER_STATE_IDLE && Player_phase() != PLAYER_STATE_PREPARE_PLAYING
					&& !(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING))
					{
						for(uint8_t i = 0; i < Vid_media_info()->num_of_video_tracks && i < EYE_MAX; i++)
						{
							bool interrupted = false;
							uint64_t stalled_since = 0;

							while(VidConveyor_is_gen_current(msg_gen))
							{
								result = Util_decoder_video_drain(i, DEF_VID_DECORDER_SESSION_ID);

								if(result == DEF_SUCCESS)
								{
									stalled_since = 0;
									Vid_wake_converter();
									continue;
								}
								else if(result == DEF_ERR_TRY_AGAIN)//Raw buffer full: wait for the convert thread.
								{
									/* While playing, a full raw buffer normally frees a slot every frame.
									 * Safety net: if nothing moves for 3 s, give up on these last frames
									 * rather than keep playback from ending. Paused time does not count. */
									if(Player_phase() != PLAYER_STATE_PLAYING)
										stalled_since = 0;
									else if(stalled_since == 0)
										stalled_since = osGetTime();
									else if(osGetTime() - stalled_since > 3000)
									{
										DEF_LOG_STRING("Decoder drain stalled, skipping the last frames.");
										break;
									}

									if(!VidConveyor_wait_video_space(msg_gen, VID_RAW_SPACE_TIMEOUT_US))
									{
										interrupted = true;
										break;
									}
									continue;
								}

								if(result != DEF_ERR_NEED_MORE_INPUT)
									DEF_LOG_RESULT(Util_decoder_video_drain, false, result);
								break;
							}

							if(interrupted || !VidConveyor_is_gen_current(msg_gen))
								break;
						}
					}

					//Report completion (a seek or abort may already have reset the request; then do nothing).
					if(VidConveyor_is_gen_current(msg_gen))
					{
						Vid_drain_finish();
						Vid_wake_converter();
					}
					break;
				}

				case DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST:
				{
					if(!VidConveyor_is_gen_current(msg_gen))
						break;

					//Do nothing if player state is idle or prepare playing.
					if(Player_phase() == PLAYER_STATE_IDLE || Player_phase() == PLAYER_STATE_PREPARE_PLAYING)
						break;

					//Flush the decoder (preserves MVD hardware drain semantics before reopen).
					while(true)
					{
						if(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING)
							result = Util_decoder_mvd_decode(DEF_VID_DECORDER_SESSION_ID);
						else
						{
							for(uint8_t i = 0; i < Vid_media_info()->num_of_video_tracks; i++)
								result = Util_decoder_video_decode(i, DEF_VID_DECORDER_SESSION_ID);
						}

						if(result != DEF_SUCCESS && result != DEF_ERR_DECODER_TRY_AGAIN_NO_OUTPUT && result != DEF_ERR_DECODER_TRY_AGAIN)
							break;
					}

					//Request the same to convert thread, preserving the exact seek generation.
					DEF_LOG_RESULT_SMART(result, VidConveyor_clear_converter(msg_gen), (result == DEF_SUCCESS), result);

					break;
				}

				case DECODE_VIDEO_THREAD_ABORT_REQUEST:
				{

					//The decoded frames are freed by the convert thread, which may still be using them.

					//Flush the command queue (free queued packet info as well).
					while(true)
					{
						void* queued_msg = NULL;

						result = VidConveyor_receive(VID_VIDEO, &raw_event, &queued_msg, 0);
						if(result != DEF_SUCCESS)
							break;

						free(queued_msg);
					}

					//Notify we've done aborting.
					VidConveyor_notify_control(0u, DECODE_VIDEO_THREAD_FINISHED_ABORTING_NOTIFICATION);

					break;
				}

				default:
					free(message);
					break;
			}
		}
	}

	DEF_LOG_STRING("Thread exit.");
	threadExit(0);
}
