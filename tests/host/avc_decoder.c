#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include "avc_decoder.h"
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_avc.c"

static pthread_mutex_t guard=PTHREAD_MUTEX_INITIALIZER;
static _Thread_local unsigned locked;
void v2h_avc_backend_lock(void) { assert(!locked); assert(!pthread_mutex_lock(&guard)); locked=1; }
void v2h_avc_backend_unlock(void) { assert(locked); locked=0; assert(!pthread_mutex_unlock(&guard)); }
static bool read_file(void *context,uint64_t p,void *data,size_t n)
{
    return p<=INT64_MAX && !fseeko(context,(off_t)p,SEEK_SET) && fread(data,1,n,context)==n;
}
static uint32_t guarded_frame(V2hAvc *decoder,V2hAvcFrame *info)
{
    memset(info,0xa5,sizeof(*info)); V2hAvcFrame before; memcpy(&before,info,sizeof(before));
    uint32_t result=v2h_avc_frame(decoder,info);
    if(result!=V2H_AVC_OK)assert(!memcmp(info,&before,sizeof(before)));
    return result;
}
static unsigned collect(V2hAvc *decoder,FILE *output,uint32_t *last,bool draining,bool no_timestamp)
{
    unsigned count=0;
    for(;;) {
        V2hAvcFrame frame,again; *last=guarded_frame(decoder,&frame);
        if(*last!=V2H_AVC_OK) { assert(*last==V2H_AVC_AGAIN || *last==V2H_AVC_END); return count; }
        assert((frame.pts==V2H_AVC_NO_TIMESTAMP)==no_timestamp);
        assert(v2h_avc_frame(decoder,&again)==V2H_AVC_OK && again.pts==frame.pts && again.width==frame.width && again.height==frame.height && again.size==frame.size);
        uint8_t one=0; assert(v2h_avc_send(decoder,&one,1,0,0)==(draining?V2H_AVC_STATE:V2H_AVC_AGAIN) && v2h_avc_drain(decoder)==V2H_AVC_AGAIN);
        uint8_t *pixels=malloc(frame.size+32),*before=malloc(frame.size+32); assert(pixels && before);
        memset(pixels,0xa5,frame.size+32); memcpy(before,pixels,frame.size+32);
        assert(v2h_avc_copy(decoder,pixels+16,frame.size-1)==V2H_AVC_LIMIT && !memcmp(pixels,before,frame.size+32));
        assert(v2h_avc_copy(decoder,pixels+16,frame.size)==V2H_AVC_OK);
        assert(!memcmp(pixels,before,16) && !memcmp(pixels+16+frame.size,before,16));
        memcpy(before,pixels,frame.size+32);
        assert(v2h_avc_copy(decoder,pixels+16,frame.size)==V2H_AVC_STATE && !memcmp(pixels,before,frame.size+32));
        if(output)assert(fwrite(pixels+16,1,frame.size,output)==frame.size);
        free(before); free(pixels); ++count;
    }
}
static void decode(const char *path,const char *output_path)
{
    FILE *file=fopen(path,"rb"),*output=output_path?fopen(output_path,"wb"):NULL;
    assert(file && (!output_path || output) && !fseeko(file,0,SEEK_END)); off_t length=ftello(file); assert(length>=0);
    Mp4Reader reader={read_file,file,(uint64_t)length}; Mp4Movie movie;
    assert(mp4_movie_read(&reader,&movie)==MP4_MOVIE_OK);
    unsigned track=0; while(track<movie.track_count && movie.tracks[track].handler!=MP4_FOURCC('v','i','d','e'))++track;
    assert(track<movie.track_count);
    Mp4Samples samples; Mp4Box description; Mp4AvcConfig config;
    assert(mp4_samples_open(&reader,&movie.tracks[track],&samples)==MP4_SAMPLE_OK);
    assert(mp4_sample_description(&samples,1,&description)==MP4_SAMPLE_OK && mp4_avc_config(&reader,&description,&config)==MP4_SAMPLE_OK);
    uint8_t *data=malloc(config.data_size); assert(data && read_file(file,config.data_offset,data,config.data_size));
    V2hAvcConfig setup={config.width,config.height,data,config.data_size}; V2hAvc *decoder=NULL;
    assert(v2h_avc_create(&setup,&decoder)==V2H_AVC_OK && decoder);
    memset(data,0xa5,config.data_size); free(data); /* provider owns its copy */
    V2hAvcFrame info; assert(guarded_frame(decoder,&info)==V2H_AVC_AGAIN);
    uint8_t byte=0; assert(v2h_avc_copy(decoder,&byte,1)==V2H_AVC_STATE);
    assert(v2h_avc_send(decoder,&byte,(16u<<20)+1,0,0)==V2H_AVC_LIMIT);
    const uint8_t bad[]={0,0,0,0};
    assert(v2h_avc_send(decoder,bad,sizeof(bad),0,0)==V2H_AVC_BAD_STREAM);
    assert(v2h_avc_reset(decoder)==V2H_AVC_OK);
    /* Reset a retained picture, then replay from the beginning. */
    Mp4SampleCursor prime={0}; bool held=false;
    for(unsigned i=0;i<samples.sample_count && !held;++i) {
        Mp4Sample sample; assert(mp4_sample_next(&samples,&prime,&sample)==MP4_SAMPLE_OK);
        uint8_t *packet=malloc(sample.size); assert(packet && read_file(file,sample.offset,packet,sample.size));
        assert(v2h_avc_send(decoder,packet,sample.size,sample.pts,(int64_t)sample.dts)==V2H_AVC_OK); free(packet);
        uint32_t result=guarded_frame(decoder,&info); assert(result==V2H_AVC_OK || result==V2H_AVC_AGAIN); held=result==V2H_AVC_OK;
    }
    assert(held && v2h_avc_reset(decoder)==V2H_AVC_OK && guarded_frame(decoder,&info)==V2H_AVC_AGAIN);
    for(unsigned replay=0;replay<2;++replay) {
        Mp4SampleCursor cursor={0}; unsigned count=0; uint32_t last;
        for(;;) {
            Mp4Sample sample; Mp4SampleResult result=mp4_sample_next(&samples,&cursor,&sample);
            if(result==MP4_SAMPLE_END)break;
            assert(result==MP4_SAMPLE_OK && sample.description_index==1);
            uint8_t *packet=malloc(sample.size); assert(packet && read_file(file,sample.offset,packet,sample.size));
            int64_t pts=replay?V2H_AVC_NO_TIMESTAMP:sample.pts,dts=replay?V2H_AVC_NO_TIMESTAMP:(int64_t)sample.dts;
            uint32_t sent=v2h_avc_send(decoder,packet,sample.size,pts,dts);
            while(sent==V2H_AVC_AGAIN) { unsigned received=collect(decoder,replay?NULL:output,&last,false,replay!=0); assert(received && last==V2H_AVC_AGAIN); count+=received; sent=v2h_avc_send(decoder,packet,sample.size,pts,dts); }
            assert(sent==V2H_AVC_OK); free(packet);
            count+=collect(decoder,replay?NULL:output,&last,false,replay!=0); assert(last==V2H_AVC_AGAIN);
        }
        assert(v2h_avc_drain(decoder)==V2H_AVC_OK);
        count+=collect(decoder,replay?NULL:output,&last,true,replay!=0); assert(last==V2H_AVC_END && count==samples.sample_count);
        assert(guarded_frame(decoder,&info)==V2H_AVC_END);
        assert(v2h_avc_send(decoder,&byte,1,0,0)==V2H_AVC_STATE && v2h_avc_reset(decoder)==V2H_AVC_OK);
    }
    v2h_avc_destroy(decoder); fclose(file); if(output)assert(!fclose(output));
}
static void *worker(void *path) { decode(path,NULL); return NULL; }
int main(int argc,char **argv)
{
    assert(argc==3);
    V2hAvcConfig invalid={0}; V2hAvc *out=(V2hAvc *)(uintptr_t)0x1234;
    assert(v2h_avc_create(&invalid,&out)==V2H_AVC_INVALID && out==(V2hAvc *)(uintptr_t)0x1234);
    invalid=(V2hAvcConfig){4096,4096,NULL,0};
    assert(v2h_avc_create(&invalid,&out)==V2H_AVC_LIMIT && out==(V2hAvc *)(uintptr_t)0x1234);
    v2h_avc_destroy(NULL);
    decode(argv[1],argv[2]); pthread_t a,b;
    assert(!pthread_create(&a,NULL,worker,argv[1]) && !pthread_create(&b,NULL,worker,argv[1]));
    assert(!pthread_join(a,NULL) && !pthread_join(b,NULL));
    puts("AVC decoder bridge: PASS"); return 0;
}
