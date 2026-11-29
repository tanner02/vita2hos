#include "mp4_session.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define PACKET_LIMIT 64u
#define BYTE_LIMIT (16u<<20)
_Static_assert(ATOMIC_INT_LOCK_FREE==2,"packet ownership needs lock-free native counters");
struct Mp4Session {
    Mp4Allocator allocator;
    Mp4Input input;
    Mp4Movie movie;
    Mp4Samples samples[MP4_MAX_TRACKS];
    Mp4SampleCursor cursors[MP4_MAX_TRACKS],preview_cursors[MP4_MAX_TRACKS];
    Mp4Sample previews[MP4_MAX_TRACKS];
    uint32_t preview_mask;
    atomic_uint references,packets,bytes;
    bool busy,closed,prepared,enabled_only;
};
struct Mp4Packet {
    Mp4Session *owner;
    Mp4Sample sample;
    uint32_t track;
    unsigned char data[];
};
struct Mp4CodecConfig {
    Mp4Session *owner;
    Mp4CodecView view;
    unsigned char data[];
};
#if UINTPTR_MAX==UINT32_MAX
_Static_assert(sizeof(Mp4Allocator)==12,"MP4 allocator ABI");
#endif
_Static_assert(sizeof(Mp4Session)<UINT32_MAX,"allocator size transport");
_Static_assert(sizeof(Mp4Packet)+BYTE_LIMIT<=UINT32_MAX,"packet allocation size transport");
_Static_assert(sizeof(Mp4CodecConfig)+BYTE_LIMIT<=UINT32_MAX,"config allocation size transport");
static void *default_allocate(void *object,uint32_t alignment,uint32_t size)
{
    (void)object;(void)alignment;return malloc(size);
}
static void default_free(void *object,void *data) {(void)object;free(data);}
static void *allocate(const Mp4Allocator *a,uint32_t align,uint32_t size)
{
    void *p=a->allocate(a->object,align,size);
    if(p && (uintptr_t)p%align) {a->deallocate(a->object,p);return NULL;}
    return p;
}
static void drop_reference(Mp4Session *s)
{
    if(atomic_fetch_sub_explicit(&s->references,1,memory_order_acq_rel)==1) {
        Mp4Allocator allocator=s->allocator;
        allocator.deallocate(allocator.object,s);
    }
}
static Mp4SessionResult sample_result(Mp4SampleResult result)
{
    switch(result) {
    case MP4_SAMPLE_OK:return MP4_SESSION_OK;
    case MP4_SAMPLE_END:return MP4_SESSION_END;
    case MP4_SAMPLE_IO_ERROR:return MP4_SESSION_IO_ERROR;
    case MP4_SAMPLE_UNSUPPORTED:return MP4_SESSION_UNSUPPORTED;
    case MP4_SAMPLE_LIMIT:return MP4_SESSION_LIMIT;
    default:return MP4_SESSION_INVALID;
    }
}
Mp4SessionResult mp4_session_connect(const char *path,const SceAvPlayerFileReplacement *file,
                                 const Mp4Allocator *allocator,Mp4Session **out)
{
    return mp4_session_connect_controlled(path,file,allocator,NULL,out);
}
Mp4SessionResult mp4_session_connect_controlled(const char *path,const SceAvPlayerFileReplacement *file,
                                 const Mp4Allocator *allocator,Mp4ReadControl *control,Mp4Session **out)
{
    if(!path || !file || !out || (allocator && (!allocator->allocate || !allocator->deallocate)))return MP4_SESSION_INVALID;
    Mp4Allocator a=allocator?*allocator:(Mp4Allocator){NULL,default_allocate,default_free};
    Mp4Session *s=allocate(&a,_Alignof(Mp4Session),sizeof(*s));
    if(!s)return MP4_SESSION_MEMORY;
    memset(s,0,sizeof(*s));s->allocator=a;s->busy=true;
    atomic_init(&s->references,1);atomic_init(&s->packets,0);atomic_init(&s->bytes,0);
    Mp4InputResult input=mp4_input_open_controlled(&s->input,path,file,control);
    Mp4SessionResult result=MP4_SESSION_IO_ERROR;
    if(input!=MP4_INPUT_OK) {
        if(input==MP4_INPUT_INVALID)result=MP4_SESSION_INVALID;
        goto fail;
    }
    s->busy=false;*out=s;return MP4_SESSION_OK;
fail:
    if(s->input.opened)mp4_input_close(&s->input);
    a.deallocate(a.object,s);return result;
}
static Mp4SessionResult prepare_session(Mp4Session *s,bool enabled_only)
{
    if(!s)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed)return MP4_SESSION_INVALID;
    if(s->prepared)return s->enabled_only==enabled_only?MP4_SESSION_OK:MP4_SESSION_INVALID;
    s->busy=true;
    Mp4SessionResult result;
    Mp4MovieResult movie=enabled_only?mp4_movie_read_enabled(&s->input.reader,&s->movie):mp4_movie_read(&s->input.reader,&s->movie);
    if(movie!=MP4_MOVIE_OK) {
        result=movie==MP4_MOVIE_IO_ERROR?MP4_SESSION_IO_ERROR:movie==MP4_MOVIE_LIMIT?MP4_SESSION_LIMIT:
            movie==MP4_MOVIE_UNSUPPORTED?MP4_SESSION_UNSUPPORTED:MP4_SESSION_INVALID;
        goto done;
    }
    if(s->movie.fragmented) {result=MP4_SESSION_UNSUPPORTED;goto done;}
    if(enabled_only && !s->movie.track_count) {result=MP4_SESSION_INVALID;goto done;}
    for(uint32_t i=0;i<s->movie.track_count;++i) {
        result=sample_result(enabled_only ?
            mp4_samples_open_provider(&s->input.reader,&s->movie.tracks[i],&s->samples[i]) :
            mp4_samples_open(&s->input.reader,&s->movie.tracks[i],&s->samples[i]));
        if(result!=MP4_SESSION_OK)goto done;
    }
    s->enabled_only=enabled_only;s->prepared=true;result=MP4_SESSION_OK;
done:
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_prepare(Mp4Session *s) {return prepare_session(s,false);}
Mp4SessionResult mp4_session_prepare_enabled(Mp4Session *s) {return prepare_session(s,true);}
Mp4SessionResult mp4_session_open(const char *path,const SceAvPlayerFileReplacement *file,
                                 const Mp4Allocator *allocator,Mp4Session **out)
{
    if(!out)return MP4_SESSION_INVALID;
    Mp4Session *s=NULL;
    Mp4SessionResult result=mp4_session_connect(path,file,allocator,&s);
    if(result!=MP4_SESSION_OK)return result;
    result=mp4_session_prepare(s);
    if(result!=MP4_SESSION_OK) {mp4_session_close(&s);return result;}
    *out=s;return MP4_SESSION_OK;
}
const Mp4Movie *mp4_session_movie(const Mp4Session *s)
{
    return s && !s->busy && !s->closed && s->prepared?&s->movie:NULL;
}
bool mp4_session_sample_count(const Mp4Session *s,uint32_t track,uint32_t *out)
{
    if(!s || !out || s->busy || s->closed || !s->prepared || track>=s->movie.track_count)return false;
    *out=s->samples[track].sample_count;return true;
}
bool mp4_session_sample_index(const Mp4Session *s,uint32_t track,uint32_t *out)
{
    if(!s || !out || s->busy || s->closed || !s->prepared || track>=s->movie.track_count)return false;
    *out=s->cursors[track].index;return true;
}
bool mp4_session_has_sync_table(const Mp4Session *s,uint32_t track,bool *out)
{
    if(!s || !out || s->busy || s->closed || !s->prepared || track>=s->movie.track_count)return false;
    *out=s->samples[track].has_sync;return true;
}
bool mp4_session_timing_runs(const Mp4Session *s,uint32_t track,uint32_t *out)
{
    if(!s || !out || s->busy || s->closed || !s->prepared || track>=s->movie.track_count)return false;
    *out=s->samples[track].timing.count;return true;
}
Mp4SessionResult mp4_session_peek(Mp4Session *s,uint32_t track,Mp4Sample *out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    uint32_t bit=UINT32_C(1)<<track;
    if(s->preview_mask&bit) {*out=s->previews[track];return MP4_SESSION_OK;}
    s->busy=true;Mp4SampleCursor cursor=s->cursors[track];Mp4Sample sample;
    Mp4SessionResult result=sample_result(mp4_sample_next(&s->samples[track],&cursor,&sample));
    if(result==MP4_SESSION_OK) {
        s->preview_cursors[track]=cursor;s->previews[track]=sample;s->preview_mask|=bit;*out=sample;
    }
    s->busy=false;return result;
}
/* Called only with the owner operation marked busy. */
static Mp4SessionResult packet_at(Mp4Session *s,uint32_t track,Mp4Sample sample,Mp4Packet **out)
{
    if(sample.size>BYTE_LIMIT || atomic_load(&s->bytes)>BYTE_LIMIT-sample.size || atomic_load(&s->packets)>=PACKET_LIMIT)return MP4_SESSION_LIMIT;
    Mp4Packet *packet=allocate(&s->allocator,_Alignof(Mp4Packet),sizeof(*packet)+sample.size);
    if(!packet)return MP4_SESSION_MEMORY;
    if(!s->input.reader.read_at(s->input.reader.context,sample.offset,packet->data,sample.size)) {
        s->allocator.deallocate(s->allocator.object,packet);return MP4_SESSION_IO_ERROR;
    }
    packet->owner=s;packet->sample=sample;packet->track=track;
    atomic_fetch_add(&s->bytes,sample.size);atomic_fetch_add(&s->packets,1);atomic_fetch_add(&s->references,1);
    *out=packet;return MP4_SESSION_OK;
}
Mp4SessionResult mp4_session_read(Mp4Session *s,uint32_t track,Mp4Packet **out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;
    Mp4SampleCursor cursor;Mp4Sample sample;Mp4SessionResult result;
    uint32_t bit=UINT32_C(1)<<track;
    if(s->preview_mask&bit) {cursor=s->preview_cursors[track];sample=s->previews[track];result=MP4_SESSION_OK;}
    else {cursor=s->cursors[track];result=sample_result(mp4_sample_next(&s->samples[track],&cursor,&sample));}
    if(result!=MP4_SESSION_OK)goto done;
    result=packet_at(s,track,sample,out);
    if(result==MP4_SESSION_OK) {s->cursors[track]=cursor;s->preview_mask&=~bit;}
done:
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_read_index(Mp4Session *s,uint32_t track,uint32_t index,Mp4Packet **out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;Mp4SampleCursor cursor;Mp4Sample sample;
    Mp4SessionResult result=sample_result(mp4_sample_seek_index(&s->samples[track],index,&cursor,&sample));
    if(result==MP4_SESSION_OK)result=packet_at(s,track,sample,out);
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_index_dts(Mp4Session *s,uint32_t track,uint64_t target,uint32_t *out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;
    Mp4SessionResult result=sample_result(mp4_sample_index_dts(&s->samples[track],target,out));
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_sample_time(Mp4Session *s,uint32_t track,uint32_t index,Mp4SampleTime *out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;
    Mp4SessionResult result=sample_result(mp4_sample_time(&s->samples[track],index,out));
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_time_next(Mp4Session *s,uint32_t track,Mp4TimeCursor *cursor,Mp4SampleTime *out)
{
    if(!s || !cursor || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;
    Mp4SessionResult result=sample_result(mp4_sample_time_next(&s->samples[track],cursor,out));
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_reset(Mp4Session *s,uint32_t track)
{
    if(!s)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    memset(&s->cursors[track],0,sizeof(s->cursors[track]));s->preview_mask&=~(UINT32_C(1)<<track);return MP4_SESSION_OK;
}
Mp4SessionResult mp4_session_find_sync(Mp4Session *s,uint32_t track,uint32_t index,Mp4SyncDirection direction,uint32_t *out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;
    Mp4SessionResult result=sample_result(mp4_sample_find_sync(&s->samples[track],index,direction,out));
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_reposition(Mp4Session *s,uint32_t mask,const uint32_t indices[MP4_MAX_TRACKS])
{
    if(!s || (mask && !indices))return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared)return MP4_SESSION_INVALID;
    unsigned tracks=s->movie.track_count;
    uint32_t valid=tracks==32?UINT32_MAX:(UINT32_C(1)<<tracks)-1;
    if(mask&~valid)return MP4_SESSION_INVALID;
    uint32_t requested[MP4_MAX_TRACKS];Mp4SampleCursor cursors[MP4_MAX_TRACKS];
    for(unsigned i=0;i<tracks;++i)if(mask&(UINT32_C(1)<<i)) {
        requested[i]=indices[i];
        if(requested[i]>s->samples[i].sample_count)return MP4_SESSION_INVALID;
    }
    s->busy=true;Mp4SessionResult result=MP4_SESSION_OK;
    for(unsigned i=0;i<tracks;++i)if(mask&(UINT32_C(1)<<i)) {
        if(requested[i]==s->samples[i].sample_count)cursors[i]=(Mp4SampleCursor){.index=requested[i]};
        else {
            Mp4Sample sample;
            result=sample_result(mp4_sample_seek_index(&s->samples[i],requested[i],&cursors[i],&sample));
            if(result!=MP4_SESSION_OK)goto done;
        }
    }
    for(unsigned i=0;i<tracks;++i)if(mask&(UINT32_C(1)<<i))s->cursors[i]=cursors[i];
    s->preview_mask&=~mask;
done:
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_timeline(Mp4Session *s,uint32_t track,Mp4Timeline *out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;
    Mp4TimeResult result=mp4_timeline_open(&s->input.reader,&s->movie.tracks[track],s->movie.timescale,out);
    s->busy=false;
    switch(result) {
    case MP4_TIME_OK:return MP4_SESSION_OK;
    case MP4_TIME_IO_ERROR:return MP4_SESSION_IO_ERROR;
    case MP4_TIME_LIMIT:return MP4_SESSION_LIMIT;
    case MP4_TIME_UNSUPPORTED:return MP4_SESSION_UNSUPPORTED;
    default:return MP4_SESSION_INVALID;
    }
}
Mp4SessionResult mp4_session_seek_dts(Mp4Session *s,uint32_t track,uint64_t dts,bool sync,Mp4Sample *out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;
    Mp4SampleCursor cursor;Mp4Sample sample;
    Mp4SessionResult result=sample_result(mp4_sample_seek_dts(&s->samples[track],dts,sync,&cursor,&sample));
    if(result==MP4_SESSION_OK) {s->cursors[track]=cursor;s->preview_mask&=~(UINT32_C(1)<<track);*out=sample;}
    s->busy=false;return result;
}
Mp4SessionResult mp4_session_codec_config(Mp4Session *s,uint32_t track,uint32_t index,Mp4CodecConfig **out)
{
    if(!s || !out)return MP4_SESSION_INVALID;
    if(s->busy)return MP4_SESSION_BUSY;
    if(s->closed || !s->prepared || track>=s->movie.track_count)return MP4_SESSION_INVALID;
    s->busy=true;
    Mp4Box description;Mp4CodecView view={.track=track,.description_index=index};
    Mp4SessionResult result=sample_result(mp4_sample_description(&s->samples[track],index,&description));
    if(result!=MP4_SESSION_OK)goto done;
    view.sample_entry=description.type;uint64_t offset;
    if(description.type==MP4_FOURCC('a','v','c','1') || description.type==MP4_FOURCC('a','v','c','3')) {
        view.kind=MP4_CODEC_AVC;
        result=sample_result(mp4_avc_config(&s->input.reader,&description,&view.metadata.avc));
        offset=view.metadata.avc.data_offset;view.size=view.metadata.avc.data_size;
    } else if(description.type==MP4_FOURCC('m','p','4','a')) {
        view.kind=MP4_CODEC_MPEG4_AUDIO;
        result=sample_result(mp4_audio_config(&s->input.reader,&description,&view.metadata.audio));
        offset=view.metadata.audio.data_offset;view.size=view.metadata.audio.data_size;
    } else {result=MP4_SESSION_UNSUPPORTED;goto done;}
    if(result!=MP4_SESSION_OK)goto done;
    if(view.size>BYTE_LIMIT || atomic_load(&s->bytes)>BYTE_LIMIT-view.size || atomic_load(&s->packets)>=PACKET_LIMIT) {
        result=MP4_SESSION_LIMIT;goto done;
    }
    Mp4CodecConfig *config=allocate(&s->allocator,_Alignof(Mp4CodecConfig),sizeof(*config)+view.size);
    if(!config) {result=MP4_SESSION_MEMORY;goto done;}
    if(view.size && !s->input.reader.read_at(s->input.reader.context,offset,config->data,view.size)) {
        s->allocator.deallocate(s->allocator.object,config);result=MP4_SESSION_IO_ERROR;goto done;
    }
    view.data=config->data;config->view=view;config->owner=s;
    atomic_fetch_add(&s->bytes,view.size);atomic_fetch_add(&s->packets,1);atomic_fetch_add(&s->references,1);
    *out=config;
done:
    s->busy=false;return result;
}
bool mp4_codec_config_view(const Mp4CodecConfig *config,Mp4CodecView *out)
{
    if(!config || !out)return false;
    *out=config->view;return true;
}
void mp4_codec_config_release(Mp4CodecConfig **owner)
{
    if(!owner || !*owner)return;
    Mp4CodecConfig *config=*owner;*owner=NULL;
    Mp4Session *s=config->owner;uint32_t size=config->view.size;
    s->allocator.deallocate(s->allocator.object,config);
    atomic_fetch_sub(&s->bytes,size);atomic_fetch_sub(&s->packets,1);drop_reference(s);
}
bool mp4_packet_view(const Mp4Packet *packet,Mp4PacketView *out)
{
    if(!packet || !out)return false;
    *out=(Mp4PacketView){packet->sample,packet->data,packet->track};return true;
}
void mp4_packet_release(Mp4Packet **owner)
{
    if(!owner || !*owner)return;
    Mp4Packet *packet=*owner;*owner=NULL;
    Mp4Session *s=packet->owner;uint32_t size=packet->sample.size;
    s->allocator.deallocate(s->allocator.object,packet);
    atomic_fetch_sub(&s->bytes,size);atomic_fetch_sub(&s->packets,1);drop_reference(s);
}
Mp4SessionResult mp4_session_close(Mp4Session **owner)
{
    if(!owner || !*owner)return MP4_SESSION_INVALID;
    Mp4Session *s=*owner;
    if(s->busy)return MP4_SESSION_BUSY;
    s->busy=true;s->closed=true;
    Mp4InputResult result=mp4_input_close(&s->input);
    *owner=NULL;drop_reference(s);
    return result==MP4_INPUT_OK?MP4_SESSION_OK:MP4_SESSION_IO_ERROR;
}
