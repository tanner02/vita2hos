/* Generated-owned-media integration driver; no guest or native execution. */
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mp4_session.h"

typedef struct {
    const unsigned char *data;
    size_t size;
    uint64_t calls,bytes;
    unsigned opens,closes;
} Source;

static int open_source(void *object,const char *path)
{ Source *s=object;assert(!strcmp(path,"owned-interleaved.mp4"));++s->opens;return 0; }
static int close_source(void *object)
{ ++((Source *)object)->closes;return 0; }
static uint64_t size_source(void *object) {return ((Source *)object)->size;}
static int read_source(void *object,uint8_t *data,uint64_t offset,uint32_t size)
{
    Source *s=object;
    assert(offset<=s->size && size<=s->size-offset && size<=INT32_MAX);
    ++s->calls;s->bytes+=size;
    memcpy(data,s->data+(size_t)offset,size);
    return (int)size;
}

int main(int argc,char **argv)
{
    if(argc!=3 || (strcmp(argv[2],"direct") && strcmp(argv[2],"cached"))) {
        fprintf(stderr,"usage: %s generated.mp4 direct|cached\n",argv[0]);return 2;
    }
    FILE *file=fopen(argv[1],"rb");assert(file);
    assert(!fseek(file,0,SEEK_END));long length=ftell(file);assert(length>4*65536);
    assert(!fseek(file,0,SEEK_SET));
    unsigned char *original=malloc((size_t)length);assert(original);
    assert(fread(original,1,(size_t)length,file)==(size_t)length);assert(!fclose(file));
    Source source={.data=original,.size=(size_t)length};
    SceAvPlayerFileReplacement callbacks={&source,open_source,close_source,read_source,size_source};
    bool cached=!strcmp(argv[2],"cached");
    Mp4ReadControl *control=cached?mp4_read_control_create():NULL;
    assert(!cached || control);
    Mp4Session *session=NULL;
    assert(mp4_session_connect_controlled("owned-interleaved.mp4",&callbacks,NULL,control,&session)==MP4_SESSION_OK);
    assert(source.opens==1 && !source.calls && !source.closes && !mp4_session_movie(session));
    assert(mp4_session_prepare(session)==MP4_SESSION_OK);
    const Mp4Movie *movie=mp4_session_movie(session);assert(movie && movie->track_count==2);
    unsigned tracks=movie->track_count,remaining=tracks;
    uint32_t expected[MP4_MAX_TRACKS]={0},seen[MP4_MAX_TRACKS]={0};
    bool ended[MP4_MAX_TRACKS]={false};
    for(unsigned track=0;track<tracks;++track) {
        assert(mp4_session_sample_count(session,track,&expected[track]) && expected[track]);
        printf("TRACK %u %u\n",track,expected[track]);
    }
    uint64_t packets=0,payload_bytes=0;
    while(remaining)for(unsigned track=0;track<tracks;++track) {
        if(ended[track])continue;
        Mp4Packet *packet=NULL;
        Mp4SessionResult result=mp4_session_read(session,track,&packet);
        if(result==MP4_SESSION_END) {
            assert(!packet && seen[track]==expected[track]);ended[track]=true;--remaining;continue;
        }
        assert(result==MP4_SESSION_OK && packet);
        Mp4PacketView view;assert(mp4_packet_view(packet,&view) && view.track==track);
        const Mp4Sample *sample=&view.sample;
        assert(sample->offset<=source.size && sample->size<=source.size-sample->offset);
        assert(!memcmp(view.data,original+(size_t)sample->offset,sample->size));
        assert(seen[track]<expected[track]);
        printf("PACKET %u %u %" PRIu64 " %u %" PRIu64 " %" PRId64 " %u %u %u ",
            track,seen[track],sample->offset,sample->size,sample->dts,sample->pts,
            sample->duration,sample->description_index,(unsigned)sample->sync);
        const unsigned char *payload=view.data;
        for(uint32_t i=0;i<sample->size;++i)printf("%02x",payload[i]);
        putchar('\n');++seen[track];++packets;payload_bytes+=sample->size;
        mp4_packet_release(&packet);assert(!packet);
    }
    assert(mp4_session_close(&session)==MP4_SESSION_OK && !session);
    assert(source.opens==1 && source.closes==1);
    mp4_read_control_destroy(control);
    printf("{\"mode\":\"%s\",\"file_bytes\":%zu,\"callback_calls\":%" PRIu64
           ",\"callback_bytes\":%" PRIu64 ",\"packets\":%" PRIu64 ",\"payload_bytes\":%" PRIu64 "}\n",
           argv[2],source.size,source.calls,source.bytes,packets,payload_bytes);
    free(original);return 0;
}
