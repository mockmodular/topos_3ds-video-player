#include "vid_subtitle.h"
#include "libavformat/avformat.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void parser_tests(void)
{
    char out[SUB_TEXT_CAP];
    uint32_t order;
    Sub_language(out, "sdf-\\~GS3Fweg");
    assert(!strcmp(out, "sdfgs3fw"));
    Sub_language(out, "-?!");
    assert(!strcmp(out, "und"));
    assert(Sub_plain(out, "{\\pos(0,0)}A{\\p1}m 0 2 l 5 7{\\p0}B\\N{\\k20}C", true, 0));
    assert(!strcmp(out, "AB\nC"));
    assert(!Sub_plain(out, "{\\p2}m 1 1 l 2 2", true, 0));
    assert(Sub_plain(out, "x\\ny\\hZ{\\q2}\\n!", true, 0));
    assert(!strcmp(out, "x y Z\n!"));
    assert(Sub_plain(out, "2 < 4, <i>A&amp;B</i>", false, 0));
    assert(!strcmp(out, "2 < 4, A&B"));
    assert(!Sub_packet_text(out, "1,2,3", true, 0, &order));
    assert(Sub_packet_text(out, "45,0,Default,,0,0,0,,hello, world", true, 0, &order));
    assert(order == 45 && !strcmp(out, "hello, world"));
    SubCue cues[] = {{1, 20, 0, "a", 20}, {5, 10, 1, "b", 20}};
    SubFile file = {cues, 2};
    assert(Sub_first(&file, 10) == 0 && Sub_first(&file, 20) == 2);
    puts("PASS parser, language keys, overlaps and half-open times");
}

static void sidecar_tests(const char *dir)
{
    AVFormatContext fmt = {0};
    VidSubPrefs prefs = {.enabled = true, .external = true, .pixels = 16};
    char out[SUB_TEXT_CAP];
    const char *names[] = {"all.film.mkv", "pair.film.mkv", "last.film.mkv", "tagged.film.mkv"};
    const char *expect[] = {"srt", "ass", "ssa", NULL};
    VidSub_init(prefs);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        char path[1024];
        int n = snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        assert(n > 0 && (size_t)n < sizeof(path));
        VidSub_open(path, &fmt);
        assert(VidSub_snapshot(500, out) == (expect[i] != NULL));
        if (expect[i]) assert(!strcmp(out, expect[i]));
        VidSub_close();
    }
    puts("PASS exact basename only, one subtitle, SRT > ASS > SSA");
}

int main(int argc,char**argv){
    assert(argc == 4);
    sidecar_tests(argv[3]);
    parser_tests();
    char buf[SUB_TEXT_CAP],label[32];
    for(int f=1;f<=2;f++){
        AVFormatContext *fmt=NULL;
        assert(!avformat_open_input(&fmt,argv[f],NULL,NULL));
        assert(avformat_find_stream_info(fmt,NULL)>=0);
        VidSubPrefs prefs={.pixels=16};
        VidSub_init(prefs);
        VidSub_filter(fmt);
        VidSub_open(argv[f],fmt);
        assert(!VidSub_reading() && !VidSub_snapshot(50,buf));
        for(int i=3;i<7;i++) assert(fmt->streams[i]->discard==AVDISCARD_ALL);
        prefs.enabled=true;
        VidSub_apply(prefs,0);
        assert(VidSub_filter(fmt));
        assert(fmt->nb_streams==7);
        AVPacket *pkt=av_packet_alloc();
        int packets=0;
        while(av_read_frame(fmt,pkt)>=0) {
            if(pkt->stream_index>=3) {VidSub_packet(fmt,pkt);packets++;}
            av_packet_unref(pkt);
        }
        printf("%s: %d packets\n",argv[f],packets);
        for(int i=0;i<4;i++){
            VidSub_label(label,sizeof(label));printf("track %s\n",label);
            if(i==1)assert(strstr(label,"sdfgs3fw"));
            for(int j=0;j<30;j++){
                assert(VidSub_snapshot(j*5000+900,buf));
                char expected[32];sprintf(expected,"%c%02d",65+i,j+1);
                if(strncmp(buf,expected,3))printf("got '%s', expected %s\n",buf,expected);
                assert(!strncmp(buf,expected,3));
                if(i==2 && j==18) assert(!strcmp(buf,"C19 我们在这里相遇\nHere our paths cross"));
                assert(!strstr(buf,"\\")&&!strstr(buf,"{")&&!strstr(buf,"<i>")&&!strstr(buf,"m 0 0"));
                assert(strchr(buf,'\n')&&!strchr(strchr(buf,'\n')+1,'\n'));
            }
            VidSub_step(&prefs,1);
        }
        assert(!VidSub_snapshot(150901,buf));
        prefs.external=true;
        VidSub_apply(prefs,0);assert(VidSub_filter(fmt));
        for(int j=29;j>=0;j--) {
            assert(VidSub_snapshot(j*5000+1000,buf));
            assert(buf[0]==(f==1?'B':'C'));
            if(f==2 && j==18) assert(!strcmp(buf,"C19 我们在这里相遇\nHere our paths cross"));
        }
        prefs.enabled=false;VidSub_apply(prefs,0);
        assert(!VidSub_snapshot(1500,buf));
        VidSub_close();
        prefs.enabled=true;prefs.external=false;VidSub_apply(prefs,0);
        VidSub_open(argv[f],fmt);VidSub_filter(fmt);
        for(int j=0;j<6;++j){
            int ms=12400+j*14900;
            VidSub_preroll(fmt,ms);
            assert(!avformat_seek_file(fmt,-1,INT64_MIN,ms*1000LL,ms*1000LL,AVSEEK_FLAG_BACKWARD));
            while(av_read_frame(fmt,pkt)>=0){
                if(pkt->stream_index>=3)VidSub_packet(fmt,pkt);
                int done=pkt->stream_index==0&&pkt->pts>ms+500;
                av_packet_unref(pkt);
                if(done)break;
            }
            int ok=VidSub_snapshot(ms,buf);
            printf("seek %d => %d %.3s\n",ms,ok,buf);assert(ok);
        }
        VidSub_close();
        /* Duplicate language labels must remain independently selectable. */
        av_dict_set(&fmt->streams[4]->metadata,"language","ENG",0);
        VidSub_open("missing/movie.mkv",fmt);
        VidSub_step(&prefs,1);
        assert(prefs.occurrence==1 && !strcmp(prefs.language,"eng"));
        prefs.external=true;
        VidSub_apply(prefs,0);
        assert(VidSub_reading());
        VidSub_label(label,sizeof(label));
        assert(!strcmp(label,"2/4  eng"));
        VidSub_close();
        VidSub_open("missing/movie.mkv",fmt);
        VidSub_label(label,sizeof(label));
        assert(!strcmp(label,"2/4  eng"));
        VidSub_close();
        fmt->nb_streams=3;
        prefs.external=false;
        VidSub_apply(prefs,0);
        VidSub_open(argv[f],fmt);
        assert(!VidSub_reading() && VidSub_snapshot(1500,buf));
        VidSub_close();
        fmt->nb_streams=7;
        av_packet_free(&pkt);
        avformat_close_input(&fmt);
    }
    puts("PASS live FFmpeg demux and subtitles");
}
