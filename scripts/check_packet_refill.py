"""Host checks of production refill policy and reader, with deterministic queues/I/O."""
import argparse
import pathlib
import re
import subprocess
import tempfile

from check_y2r_frame_ref import function

ROOT = pathlib.Path(__file__).resolve().parents[1]
PREAMBLE = r'''
#include <assert.h>
#define Player_phase() (vid_player.state)
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
enum { PLAYER_STATE_IDLE, PLAYER_STATE_PREPARE_PLAYING, PLAYER_STATE_PLAYING,
 PLAYER_STATE_PAUSE, PLAYER_STATE_BUFFERING, PLAYER_STATE_SEEKING, PLAYER_STATE_PREPARE_SEEKING };
typedef enum { NONE_REQUEST, READ_PACKET_THREAD_READ_PACKET_REQUEST,
 READ_PACKET_THREAD_SEEK_REQUEST, READ_PACKET_THREAD_ABORT_REQUEST } Vid_command;
enum { READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION=10,
 READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION,
 READ_PACKET_THREAD_QUIESCED_NOTIFICATION, READ_PACKET_THREAD_FAILED_NOTIFICATION,
 READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION,
 READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION };
#define DEF_SUCCESS 0
#define Vid_queue_add_control(q,e,o) Util_queue_add(q,e,NULL,0,o)
#define DEF_ERR_END_OF_FILE 4
#define DEF_ERR_OTHER 1
#define DEF_ERR_TRY_AGAIN 2
#define DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS 3
#define DEF_VID_DECORDER_SESSION_ID 0
#define DEF_THREAD_ACTIVE_SLEEP_TIME 50000
#define DEF_THREAD_INACTIVE_SLEEP_TIME 100000
#define QUEUE_OP_TIMEOUT_US 100000
#define QUEUE_OPTION_NONE 0
#define QUEUE_OPTION_DO_NOT_ADD_IF_EXIST 1
#define MEDIA_SEEK_FLAG_BACKWARD 0
#define DEF_LOG_STRING(...) ((void)0)
#define DEF_LOG_RESULT(...) ((void)0)
#define DEF_LOG_RESULT_SMART(r, call, ...) ((r)=(call))
static struct { int state, num_of_video_tracks; bool thread_run, thread_suspend;
 int read_packet_thread_command_queue, decode_thread_notification_queue;
 double demux_ms; } vid_player;
#define Vid_media_info() (&vid_player)
#define Vid_seek_plan() vid_player
#define Vid_pipeline_running() vid_player.thread_run
enum {VID_READER, VID_NOTICES};
#define Queue_data int
#define VidConveyor_receive(c,e,p,t) Util_queue_get(Vid_channel(c),e,p,t)
#define Vid_channel(c) ((c)==VID_READER? &vid_player.read_packet_thread_command_queue : &vid_player.decode_thread_notification_queue)
static uint32_t mock_seek_id = 0;
static uint32_t Vid_seek_id(void) { return mock_seek_id; }
static uint32_t Vid_tag(uint32_t id, uint32_t op) { return id | op; }
static void VidConveyor_unpack(uint32_t raw, uint32_t *g, uint32_t *op) { *g = raw & ~255u; *op = raw & 255u; }
static bool VidConveyor_is_gen_current(uint32_t g) { return g == 0u || g == mock_seek_id; }
#define VidConveyor_diag_inc_stale_read() ((void)0)
static unsigned packets, reads, requests, notifications[20], queue_gets, sleeps;
static unsigned stop_after, eof_after;
static bool fail_seek, fail_read;
static unsigned seeks;
static bool io_abort, fail_queue, concurrent_consumer;
static int pending_control, initial_command;
static uint32_t last_notice_gen;
static uint16_t Util_decoder_get_available_packet_num(int s) { (void)s; return packets; }
static bool Util_decoder_io_abort_requested(int s) { (void)s; return io_abort; }
static unsigned Util_queue_add(int* q, unsigned e, void* p, unsigned t, unsigned o) {
 (void)p; (void)t; (void)o;
 if(fail_queue) return DEF_ERR_OTHER;
 if(q==&vid_player.read_packet_thread_command_queue) requests++;
 else { last_notice_gen = e & ~255u; notifications[e & 255u]++; }
 return DEF_SUCCESS;
}
static unsigned VidConveyor_notify(uint32_t g, unsigned n) {
 return Util_queue_add(Vid_channel(VID_NOTICES), Vid_tag(g, n), NULL, 0, 0);
}
static unsigned VidConveyor_notify_control(uint32_t g, unsigned n) {
 return Util_queue_add(Vid_channel(VID_NOTICES), Vid_tag(g, n), NULL, 0, 0);
}
static unsigned Util_queue_get(int* q, uint32_t* e, void* p, unsigned t) {
 (void)q; (void)p; (void)t;
 if(queue_gets++==0) { *e=initial_command; return DEF_SUCCESS; }
 vid_player.thread_run=false; return DEF_ERR_TRY_AGAIN;
}
static bool Util_queue_check_event_exist(int* q, int e) {
 (void)q; return pending_control==e && reads>=stop_after;
}
static unsigned Util_decoder_read_packet(int s) {
 (void)s;
 if(fail_read) return DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS;
 if(eof_after && reads==eof_after) return DEF_ERR_END_OF_FILE;
 reads++; packets++;
 assert(packets<=VID_PACKET_HIGH_WATER_MARK);
 if(concurrent_consumer && !(reads%2)) packets--;
 return DEF_SUCCESS;
}
static unsigned Util_decoder_seek(double t, int f, int s) {
 (void)t; (void)f; (void)s; seeks++; return fail_seek ? DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS : DEF_SUCCESS;
}
static void Util_decoder_clear_cache_packet(int s) { (void)s; packets=0; }
static void Util_decoder_clear_io_abort(int s) { (void)s; io_abort=false; }
static void Util_sleep(unsigned t) { (void)t; sleeps++; }
static void threadExit(int e) { (void)e; }
static void reset(unsigned n) {
 fail_seek=fail_read=false; seeks=0; vid_player.num_of_video_tracks=0;
 packets=n; reads=requests=queue_gets=sleeps=0; stop_after=eof_after=0;
 io_abort=fail_queue=concurrent_consumer=false; pending_control=0;
 mock_seek_id=0; last_notice_gen=0;
 initial_command=READ_PACKET_THREAD_READ_PACKET_REQUEST;
 for(int i=0;i<20;i++) notifications[i]=0;
 vid_player.state=PLAYER_STATE_PLAYING;
 vid_player.thread_run=true; vid_player.thread_suspend=false;
}
'''
TESTS = r'''
int main(void) {
 bool active=false;
 reset(64); Vid_pump_request_refill(&active,false); assert(!active && !requests);
 packets--; Vid_pump_request_refill(&active,false); assert(active && requests==1);
 packets=0; Vid_pump_request_refill(&active,false); assert(requests==1);
 /* Completion arriving after consumption must still restart an empty cache. */
 active=false; Vid_pump_request_refill(&active,false); assert(active && requests==2);
 active=false; Vid_pump_request_refill(&active,true); assert(!active && requests==2);
 io_abort=true; Vid_pump_request_refill(&active,false); assert(!active && requests==2);
 io_abort=false; vid_player.state=PLAYER_STATE_PREPARE_SEEKING;
 Vid_pump_request_refill(&active,false); assert(!active && requests==2);
 vid_player.state=PLAYER_STATE_SEEKING;
 Vid_pump_request_refill(&active,false); assert(active && requests==3);
 active=false; fail_queue=true;
 Vid_pump_request_refill(&active,false); assert(!active);
 fail_queue=false; Vid_pump_request_refill(&active,false); assert(active && requests==4);
 reset(0); Vid_read_packet_thread(NULL); assert(reads==128 && packets==128);
 assert(notifications[READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION]==1);
 reset(127); Vid_read_packet_thread(NULL); assert(reads==1 && packets==128);
 reset(128); Vid_read_packet_thread(NULL); assert(reads==0);
 reset(0); concurrent_consumer=true; Vid_read_packet_thread(NULL);
 assert(reads>128 && packets==128);
 reset(0); eof_after=5; Vid_read_packet_thread(NULL); assert(reads==5);
 assert(notifications[READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION]==1);
 reset(0); pending_control=READ_PACKET_THREAD_SEEK_REQUEST; stop_after=3;
 Vid_read_packet_thread(NULL); assert(reads==3);
 reset(0); mock_seek_id=512; initial_command=Vid_tag(512, READ_PACKET_THREAD_READ_PACKET_REQUEST);
 pending_control=Vid_tag(512, READ_PACKET_THREAD_SEEK_REQUEST); stop_after=3;
 Vid_read_packet_thread(NULL); assert(reads==3 && last_notice_gen==512);
 reset(0); mock_seek_id=512; initial_command=Vid_tag(512, READ_PACKET_THREAD_READ_PACKET_REQUEST);
 pending_control=Vid_tag(256, READ_PACKET_THREAD_SEEK_REQUEST);
 Vid_read_packet_thread(NULL); assert(reads==128);
 reset(0); pending_control=READ_PACKET_THREAD_ABORT_REQUEST;
 Vid_read_packet_thread(NULL); assert(reads==0);
 reset(0); io_abort=true; Vid_read_packet_thread(NULL); assert(reads==0);
 reset(20); initial_command=READ_PACKET_THREAD_SEEK_REQUEST;
 Vid_read_packet_thread(NULL); assert(!packets);
 assert(seeks==1 && notifications[READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION]==1);
 reset(20); initial_command=READ_PACKET_THREAD_SEEK_REQUEST; fail_seek=true;
 Vid_read_packet_thread(NULL); assert(packets==20 && seeks==1);
 assert(notifications[READ_PACKET_THREAD_FAILED_NOTIFICATION]==1);
 assert(!notifications[READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION]);
 reset(20); initial_command=READ_PACKET_THREAD_SEEK_REQUEST; vid_player.num_of_video_tracks=1;
 Vid_read_packet_thread(NULL); assert(!seeks && packets==20);
 assert(notifications[READ_PACKET_THREAD_QUIESCED_NOTIFICATION]==1);
 assert(!notifications[READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION]);
 reset(0); fail_read=true; Vid_read_packet_thread(NULL);
 assert(notifications[READ_PACKET_THREAD_FAILED_NOTIFICATION]==1);
 assert(!notifications[READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION]);
 reset(0); initial_command=READ_PACKET_THREAD_ABORT_REQUEST; io_abort=true;
 Vid_read_packet_thread(NULL); assert(!io_abort);
 assert(notifications[READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION]==1);
 /* Generation-tagged stale read/seek requests are dropped immediately; current gen propagates tag. */
 reset(0); mock_seek_id=512; initial_command=Vid_tag(256, READ_PACKET_THREAD_READ_PACKET_REQUEST);
 Vid_read_packet_thread(NULL); assert(reads==0 && !notifications[READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION]);
 reset(0); mock_seek_id=512; initial_command=Vid_tag(256, READ_PACKET_THREAD_SEEK_REQUEST);
 Vid_read_packet_thread(NULL); assert(!seeks && !notifications[READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION]);
 reset(0); mock_seek_id=512; eof_after=2; initial_command=Vid_tag(512, READ_PACKET_THREAD_READ_PACKET_REQUEST);
 Vid_read_packet_thread(NULL); assert(reads==2 && notifications[READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION]==1 && last_notice_gen==512);
 puts("PASS: 64/128 boundaries, deduplication, delayed completion, EOF, seek, abort, generation tagging, concurrent consumption");
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='gcc')
    args = parser.parse_args()
    state = (ROOT / 'include/vid_state.h').read_text(encoding='utf-8')
    constants = '\n'.join(re.findall(r'^#define VID_PACKET_.*WATER_MARK[^\n]*', state, re.M))
    source = (ROOT / 'source/player/vid_pump.c').read_text(encoding='utf-8')
    assert 'DEF_DECODER_MAX_CACHE_PACKETS / 2' not in source
    start = source.index('result = Util_decoder_parse_packet(')
    consume = source[start:source.index('Vid_session_note_progress();', start)]
    assert consume.index('else if(result != DEF_SUCCESS)') < consume.rindex('Vid_pump_request_refill(')
    code = constants + '\n' + PREAMBLE
    code += function('source/media/vid_conveyor.c', 'VidConveyor_reader_interrupted')
    code += function('source/media/vid_conveyor.c', 'VidConveyor_request_read')
    code += function('source/player/vid_pump.c', 'Vid_pump_request_refill')
    code += function('source/media/vid_reader.c', 'Vid_read_packet_thread') + TESTS
    with tempfile.TemporaryDirectory() as tmp:
        c = pathlib.Path(tmp) / 'refill.c'
        exe = pathlib.Path(tmp) / 'refill.exe'
        c.write_text(code, encoding='utf-8')
        subprocess.run([args.cc, '-std=c99', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    main()
