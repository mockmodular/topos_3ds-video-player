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
 double seek_demux_pos_ms; } vid_player;
#define Vid_pipeline_running() vid_player.thread_run
enum {VID_READER, VID_NOTICES};
#define Vid_channel(c) ((c)==VID_READER? &vid_player.read_packet_thread_command_queue : &vid_player.decode_thread_notification_queue)
static unsigned packets, reads, requests, notifications[20], queue_gets, sleeps;
static unsigned stop_after, eof_after;
static bool fail_seek, fail_read;
static unsigned seeks;
static bool io_abort, fail_queue, concurrent_consumer;
static int pending_control, initial_command;
static uint16_t Util_decoder_get_available_packet_num(int s) { (void)s; return packets; }
static bool Util_decoder_io_abort_requested(int s) { (void)s; return io_abort; }
static unsigned Util_queue_add(int* q, unsigned e, void* p, unsigned t, unsigned o) {
 (void)p; (void)t; (void)o;
 if(fail_queue) return DEF_ERR_OTHER;
 if(q==&vid_player.read_packet_thread_command_queue) requests++;
 else notifications[e]++;
 return DEF_SUCCESS;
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
 initial_command=READ_PACKET_THREAD_READ_PACKET_REQUEST;
 for(int i=0;i<20;i++) notifications[i]=0;
 vid_player.state=PLAYER_STATE_PLAYING;
 vid_player.thread_run=true; vid_player.thread_suspend=false;
}
'''
TESTS = r'''
int main(void) {
 bool active=false;
 reset(64); vid_request_packet_refill(&active,false); assert(!active && !requests);
 packets--; vid_request_packet_refill(&active,false); assert(active && requests==1);
 packets=0; vid_request_packet_refill(&active,false); assert(requests==1);
 /* Completion arriving after consumption must still restart an empty cache. */
 active=false; vid_request_packet_refill(&active,false); assert(active && requests==2);
 active=false; vid_request_packet_refill(&active,true); assert(!active && requests==2);
 io_abort=true; vid_request_packet_refill(&active,false); assert(!active && requests==2);
 io_abort=false; vid_player.state=PLAYER_STATE_PREPARE_SEEKING;
 vid_request_packet_refill(&active,false); assert(!active && requests==2);
 vid_player.state=PLAYER_STATE_SEEKING;
 vid_request_packet_refill(&active,false); assert(active && requests==3);
 active=false; fail_queue=true;
 vid_request_packet_refill(&active,false); assert(!active);
 fail_queue=false; vid_request_packet_refill(&active,false); assert(active && requests==4);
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
 puts("PASS: 64/128 boundaries, deduplication, delayed completion, EOF, seek, abort, concurrent consumption");
}
'''


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cc', default='gcc')
    args = parser.parse_args()
    state = (ROOT / 'include/vid_state.h').read_text(encoding='utf-8')
    constants = '\n'.join(re.findall(r'^#define VID_PACKET_.*WATER_MARK[^\n]*', state, re.M))
    source = (ROOT / 'source/player/vid_decode.c').read_text(encoding='utf-8')
    assert 'DEF_DECODER_MAX_CACHE_PACKETS / 2' not in source
    start = source.index('result = Util_decoder_parse_packet(')
    consume = source[start:source.index('vid_decode_seek_mark_progress();', start)]
    assert consume.index('else if(result != DEF_SUCCESS)') < consume.rindex('vid_request_packet_refill(')
    code = constants + '\n' + PREAMBLE
    code += function('source/player/vid_decode.c', 'vid_request_packet_refill')
    code += function('source/media/vid_reader.c', 'Vid_read_packet_thread') + TESTS
    with tempfile.TemporaryDirectory() as tmp:
        c = pathlib.Path(tmp) / 'refill.c'
        exe = pathlib.Path(tmp) / 'refill.exe'
        c.write_text(code, encoding='utf-8')
        subprocess.run([args.cc, '-std=c99', '-Wall', '-Wextra', '-Werror', str(c), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    main()
