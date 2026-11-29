#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_input.c"
#include "../../source/mp4_avc.c"
#include "../../source/mp4_audio.c"
#include "../../source/mp4_time.c"
#include "../../source/mp4_session.c"
#include "mp4_session_fixture.h"
#include "mp4_codec_fixture.h"

typedef struct {atomic_uint attempts,allocated,freed;unsigned fail;bool misalign;} Memory;
typedef struct {
    unsigned char data[32768];uint64_t size,payload_start,fail_offset;
    unsigned opens,closes,reads,payload_reads,fail_read;int open_error,close_error;
    bool fail_all,fail_payload,fail_config,recursive,fast;Mp4Session **owner;
    uint32_t *mutate_indices;
} File;
static void *memory_allocate(void *object,uint32_t alignment,uint32_t size)
{
    Memory *m=object;unsigned n=atomic_fetch_add(&m->attempts,1)+1;
    assert(alignment && !(alignment&(alignment-1)));
    if(n==m->fail)return NULL;
    void *p=malloc(size+(m->misalign?1:0));assert(p);atomic_fetch_add(&m->allocated,1);
    return m->misalign?(char *)p+1:p;
}
static void memory_free(void *object,void *data)
{
    Memory *m=object;assert(data);atomic_fetch_add(&m->freed,1);free(m->misalign?(char *)data-1:data);
}
static void balance(Memory *m) {assert(atomic_load(&m->allocated)==atomic_load(&m->freed));}
static void recurse(File *f)
{
    if(!f->recursive)return;
    assert(f->owner && *f->owner);
    assert(mp4_session_close(f->owner)==MP4_SESSION_BUSY);
    assert(mp4_session_prepare(*f->owner)==MP4_SESSION_BUSY);
    assert(mp4_session_prepare_enabled(*f->owner)==MP4_SESSION_BUSY);
    assert(mp4_session_reset(*f->owner,0)==MP4_SESSION_BUSY);
    Mp4Sample next;assert(mp4_session_peek(*f->owner,0,&next)==MP4_SESSION_BUSY);
    Mp4Packet *p=NULL;assert(mp4_session_read(*f->owner,0,&p)==MP4_SESSION_BUSY && !p);
    assert(!mp4_session_movie(*f->owner));
    uint32_t count=123;assert(!mp4_session_sample_count(*f->owner,0,&count) && count==123);
    assert(!mp4_session_sample_index(*f->owner,0,&count) && count==123);
    assert(mp4_session_find_sync(*f->owner,0,0,MP4_SYNC_AFTER,&count)==MP4_SESSION_BUSY && count==123);
    assert(mp4_session_reposition(*f->owner,0,NULL)==MP4_SESSION_BUSY);
    assert(mp4_session_index_dts(*f->owner,0,0,&count)==MP4_SESSION_BUSY && count==123);
    assert(!mp4_session_timing_runs(*f->owner,0,&count) && count==123);
    Mp4SampleTime time;Mp4TimeCursor timed={0};
    assert(mp4_session_sample_time(*f->owner,0,0,&time)==MP4_SESSION_BUSY);
    assert(mp4_session_time_next(*f->owner,0,&timed,&time)==MP4_SESSION_BUSY && !timed.index);
    bool sync=true;assert(!mp4_session_has_sync_table(*f->owner,0,&sync) && sync);
    Mp4Packet *indexed=NULL;assert(mp4_session_read_index(*f->owner,0,1,&indexed)==MP4_SESSION_BUSY && !indexed);
    Mp4Timeline timeline;assert(mp4_session_timeline(*f->owner,0,&timeline)==MP4_SESSION_BUSY);
    Mp4Sample preview;assert(mp4_session_seek_dts(*f->owner,0,0,false,&preview)==MP4_SESSION_BUSY);
    Mp4CodecConfig *config=NULL;assert(mp4_session_codec_config(*f->owner,0,1,&config)==MP4_SESSION_BUSY && !config);
}
static int file_open(void *object,const char *path)
{
    File *f=object;assert(!strcmp(path,"owned"));++f->opens;return f->open_error;
}
static int file_close(void *object)
{
    File *f=object;recurse(f);++f->closes;return f->close_error;
}
static uint64_t file_size(void *object) {return ((File *)object)->size;}
static int file_read(void *object,uint8_t *data,uint64_t offset,uint32_t size)
{
    File *f=object;recurse(f);++f->reads;
    if(f->mutate_indices)f->mutate_indices[1]=2;
    assert(offset<=f->size && size<=f->size-offset);
    if(f->fail_all || f->reads==f->fail_read || (f->fail_config && offset==f->fail_offset))return -1;
    if(offset>=f->payload_start) {++f->payload_reads;if(f->fail_payload)return 0;}
    uint32_t n=f->fast?size:size>7?7:size;
    memset(data,0x47,n);
    if(offset<sizeof(f->data)) {
        size_t present=sizeof(f->data)-(size_t)offset;
        if(present>n)present=n;
        memcpy(data,f->data+(size_t)offset,present);
    }
    return (int)n;
}
static void init(File *f) {memset(f,0,sizeof(*f));memcpy(f->data,fixture,sizeof(fixture));f->size=sizeof(fixture);f->payload_start=FIXTURE_PAYLOAD;}
static Mp4SessionResult open_file(File *f,Memory *m,Mp4Session **out)
{
    SceAvPlayerFileReplacement io={f,file_open,file_close,file_read,file_size};
    Mp4Allocator a={m,memory_allocate,memory_free};
    return mp4_session_open("owned",&io,m?&a:NULL,out);
}
static Mp4PacketView view_track(Mp4Packet *p,unsigned index,unsigned track)
{
    Mp4PacketView v;assert(mp4_packet_view(p,&v));
    assert(v.track==track && v.sample.size==(index?5u:3u) && v.sample.dts==index*10u && v.sample.pts==(int)index*10-2);
    assert(!memcmp(v.data,index?"BYTES":"ONE",v.sample.size));return v;
}
static Mp4PacketView view(Mp4Packet *p,unsigned index) {return view_track(p,index,0);}
static void deferred_tests(void)
{
    File f;init(&f);Memory m={0};Mp4Session *s=NULL;
    SceAvPlayerFileReplacement io={&f,file_open,file_close,file_read,file_size};
    Mp4Allocator a={&m,memory_allocate,memory_free};
    assert(mp4_session_connect("owned",&io,&a,&s)==MP4_SESSION_OK);
    assert(s && f.opens==1 && !f.reads && !f.closes && !mp4_session_movie(s));
    uint32_t count=123;assert(!mp4_session_sample_count(s,0,&count) && count==123);
    assert(!mp4_session_sample_index(s,0,&count) && count==123);
    assert(mp4_session_find_sync(s,0,0,MP4_SYNC_AFTER,&count)==MP4_SESSION_INVALID && count==123);
    assert(mp4_session_reposition(s,0,NULL)==MP4_SESSION_INVALID);
    Mp4Packet *p=NULL;Mp4Sample sample;Mp4Timeline timeline;Mp4CodecConfig *config=NULL;
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_INVALID && !p);
    assert(mp4_session_reset(s,0)==MP4_SESSION_INVALID);
    assert(mp4_session_peek(s,0,&sample)==MP4_SESSION_INVALID);
    assert(mp4_session_seek_dts(s,0,0,false,&sample)==MP4_SESSION_INVALID);
    assert(mp4_session_timeline(s,0,&timeline)==MP4_SESSION_INVALID);
    assert(mp4_session_codec_config(s,0,1,&config)==MP4_SESSION_INVALID && !config && !f.reads);
    f.fail_all=true;
    assert(mp4_session_prepare(s)==MP4_SESSION_IO_ERROR && !mp4_session_movie(s) && !f.closes);
    f.fail_all=false;f.recursive=true;f.owner=&s;
    assert(mp4_session_prepare(s)==MP4_SESSION_OK && mp4_session_movie(s)->track_count==1);
    assert(mp4_session_sample_count(s,0,&count) && count==2);
    assert(!mp4_session_sample_count(s,1,&count) && count==2 && !mp4_session_sample_count(s,0,NULL));
    f.recursive=false;
    Mp4Sample again;assert(mp4_session_peek(s,0,&sample)==MP4_SESSION_OK && mp4_session_peek(s,0,&again)==MP4_SESSION_OK);
    assert(sample.offset==again.offset && sample.dts==0);
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_OK);view(p,0);mp4_packet_release(&p);
    unsigned reads=f.reads;
    assert(mp4_session_prepare(s)==MP4_SESSION_OK && f.reads==reads);
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_OK);view(p,1);
    assert(mp4_session_close(&s)==MP4_SESSION_OK && f.closes==1);view(p,1);mp4_packet_release(&p);balance(&m);
    init(&f);assert(mp4_session_connect("owned",&io,&a,&s)==MP4_SESSION_OK);
    assert(mp4_session_close(&s)==MP4_SESSION_OK && !s && !f.reads && f.closes==1);balance(&m);
}
static void preview_cache_tests(void)
{
    File f;init(&f);Memory m={0};Mp4Session *s=NULL;assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
    Mp4Sample first,again;assert(mp4_session_peek(s,0,&first)==MP4_SESSION_OK);unsigned reads=f.reads;
    assert(mp4_session_peek(s,0,&again)==MP4_SESSION_OK && f.reads==reads && !f.payload_reads && first.offset==again.offset);
    f.owner=&s;f.recursive=f.fail_payload=true;Mp4Packet *packet=NULL;
    assert(mp4_session_read(s,0,&packet)==MP4_SESSION_IO_ERROR && !packet && f.reads==reads+1);
    f.fail_payload=f.recursive=false;reads=f.reads;
    assert(mp4_session_peek(s,0,&again)==MP4_SESSION_OK && f.reads==reads && again.offset==first.offset);
    assert(mp4_session_read(s,0,&packet)==MP4_SESSION_OK && f.reads==reads+1);view(packet,0);
    assert(mp4_session_peek(s,0,&again)==MP4_SESSION_OK && again.dts==10);
    assert(mp4_session_reset(s,0)==MP4_SESSION_OK && mp4_session_peek(s,0,&again)==MP4_SESSION_OK && again.dts==0);
    assert(mp4_session_seek_dts(s,0,10,false,&again)==MP4_SESSION_OK && again.dts==10);
    assert(mp4_session_peek(s,0,&again)==MP4_SESSION_OK && again.dts==10);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);view(packet,0);mp4_packet_release(&packet);balance(&m);
}
static void indexed_packet_tests(void)
{
    File f;init(&f);Memory m={0};Mp4Session *s=NULL;assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
    f.owner=&s;f.recursive=true;Mp4Sample first,again;assert(mp4_session_peek(s,0,&first)==MP4_SESSION_OK);
    uint32_t index=123;bool sync=true;
    assert(mp4_session_has_sync_table(s,0,&sync) && !sync);
    assert(mp4_session_index_dts(s,0,10,&index)==MP4_SESSION_OK && index==1);
    assert(mp4_session_index_dts(s,0,20,&index)==MP4_SESSION_OK && index==2);
    assert(mp4_session_index_dts(s,0,21,&index)==MP4_SESSION_END && index==2);
    assert(mp4_session_timing_runs(s,0,&index) && index==1);
    Mp4SampleTime time,saved;memset(&time,0xa5,sizeof(time));saved=time;f.reads=0;
    assert(mp4_session_sample_time(s,0,1,&time)==MP4_SESSION_OK && time.dts==10 && time.pts==8 && time.duration==10 && !f.payload_reads);
    unsigned time_calls=f.reads;
    for(unsigned n=1;n<=time_calls;++n) {
        f.reads=0;f.fail_read=n;time=saved;
        assert(mp4_session_sample_time(s,0,1,&time)==MP4_SESSION_IO_ERROR && !memcmp(&time,&saved,sizeof(time)));f.fail_read=0;
    }
    assert(mp4_session_sample_index(s,0,&index) && !index);
    Mp4TimeCursor timed={0};assert(mp4_session_time_next(s,0,&timed,&time)==MP4_SESSION_OK && !time.dts && time.pts==-2);
    Mp4Packet *held=NULL;f.reads=0;assert(mp4_session_read_index(s,0,1,&held)==MP4_SESSION_OK);view(held,1);unsigned calls=f.reads;
    assert(mp4_session_sample_index(s,0,&index) && !index);
    unsigned reads=f.reads;assert(mp4_session_peek(s,0,&again)==MP4_SESSION_OK && again.offset==first.offset && f.reads==reads);
    Mp4Packet *out=(void *)1;
    for(unsigned n=1;n<=calls;++n) {
        f.reads=0;f.fail_read=n;
        assert(mp4_session_read_index(s,0,1,&out)==MP4_SESSION_IO_ERROR && out==(void *)1);f.fail_read=0;
        assert(mp4_session_sample_index(s,0,&index) && !index);reads=f.reads;
        assert(mp4_session_peek(s,0,&again)==MP4_SESSION_OK && again.offset==first.offset && f.reads==reads);
    }
    m.fail=atomic_load(&m.attempts)+1;
    assert(mp4_session_read_index(s,0,1,&out)==MP4_SESSION_MEMORY && out==(void *)1);m.fail=0;
    assert(mp4_session_read_index(s,0,2,&out)==MP4_SESSION_END && out==(void *)1);
    assert(mp4_session_read_index(s,1,0,&out)==MP4_SESSION_INVALID && out==(void *)1);
    Mp4Packet *leases[63]={0};
    for(unsigned i=0;i<63;++i)assert(mp4_session_read_index(s,0,1,&leases[i])==MP4_SESSION_OK);
    assert(mp4_session_read_index(s,0,1,&out)==MP4_SESSION_LIMIT && out==(void *)1 && mp4_session_sample_index(s,0,&index) && !index);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);view(held,1);mp4_packet_release(&held);
    for(unsigned i=0;i<63;++i){view(leases[i],1);mp4_packet_release(&leases[i]);}balance(&m);
}
static void failure_tests(void)
{
    for(unsigned mode=0;mode<7;++mode) {
        File f;init(&f);Memory m={0};Mp4Session *s=(void *)1;
        Mp4SessionResult result=MP4_SESSION_INVALID;
        if(mode==0) {m.fail=1;result=MP4_SESSION_MEMORY;}
        if(mode==1) {f.open_error=-1;result=MP4_SESSION_IO_ERROR;}
        if(mode==2) {f.fail_all=true;result=MP4_SESSION_IO_ERROR;}
        if(mode==3)f.data[0]=0xff;
        if(mode==4) {m.misalign=true;result=MP4_SESSION_MEMORY;}
        if(mode==5)memset(f.data+FIXTURE_MAPPING,0,4);
        if(mode==6) {memcpy(f.data,fixture_fragmented,sizeof(fixture_fragmented));f.size=sizeof(fixture_fragmented);result=MP4_SESSION_UNSUPPORTED;}
        assert(open_file(&f,&m,&s)==result && s==(void *)1);
        assert(f.closes==(mode==2 || mode==3 || mode==5 || mode==6));balance(&m);
    }
    File f;init(&f);Memory m={0};Mp4Session *s=NULL;
    assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
    Mp4Packet *p=(void *)1;m.fail=atomic_load(&m.attempts)+1;
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_MEMORY && p==(void *)1);
    m.fail=0;m.misalign=true;
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_MEMORY && p==(void *)1);
    m.misalign=false;
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_OK);view(p,0);mp4_packet_release(&p);
    assert(mp4_session_close(&s)==MP4_SESSION_OK && !s);balance(&m);
}
static void lifetime_tests(void)
{
    File f;init(&f);Memory m={0};Mp4Session *s=NULL;
    assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
    const Mp4Movie *movie=mp4_session_movie(s);assert(movie && movie->track_count==1 && movie->timescale==1000 && movie->duration==20);
    f.owner=&s;f.recursive=true;
    Mp4Timeline timeline;assert(mp4_session_timeline(s,0,&timeline)==MP4_SESSION_OK && !timeline.edited && timeline.duration==20);
    Mp4Timeline saved=timeline;f.fail_all=true;
    assert(mp4_session_timeline(s,0,&timeline)==MP4_SESSION_IO_ERROR && !memcmp(&timeline,&saved,sizeof(saved)));f.fail_all=false;
    assert(mp4_session_timeline(s,1,&timeline)==MP4_SESSION_INVALID && !memcmp(&timeline,&saved,sizeof(saved)));
    Mp4Packet *first=NULL,*second=(void *)1;
    assert(mp4_session_read(s,0,&first)==MP4_SESSION_OK);view(first,0);
    f.fail_payload=true;
    assert(mp4_session_read(s,0,&second)==MP4_SESSION_IO_ERROR && second==(void *)1);
    f.fail_payload=false;
    assert(mp4_session_read(s,0,&second)==MP4_SESSION_OK);view(second,1);
    Mp4Packet *end=(void *)1;
    assert(mp4_session_read(s,0,&end)==MP4_SESSION_END && end==(void *)1);
    assert(mp4_session_read(s,0,&end)==MP4_SESSION_END && end==(void *)1);
    Mp4Sample preview,saved_sample;memset(&preview,0xa5,sizeof(preview));saved_sample=preview;
    assert(mp4_session_seek_dts(s,1,0,false,&preview)==MP4_SESSION_INVALID && !memcmp(&preview,&saved_sample,sizeof(saved_sample)));
    assert(mp4_session_seek_dts(s,0,15,false,&preview)==MP4_SESSION_OK && preview.dts==10 && preview.pts==8);
    saved_sample=preview;f.fail_all=true;
    assert(mp4_session_seek_dts(s,0,0,false,&preview)==MP4_SESSION_IO_ERROR && !memcmp(&preview,&saved_sample,sizeof(saved_sample)));f.fail_all=false;
    Mp4Packet *seek_packet=NULL;assert(mp4_session_read(s,0,&seek_packet)==MP4_SESSION_OK);view(seek_packet,1);mp4_packet_release(&seek_packet);
    assert(mp4_session_seek_dts(s,0,20,false,&preview)==MP4_SESSION_END && !memcmp(&preview,&saved_sample,sizeof(saved_sample)));
    assert(mp4_session_read(s,0,&end)==MP4_SESSION_END && end==(void *)1);
    assert(mp4_session_seek_dts(s,0,0,true,&preview)==MP4_SESSION_OK && preview.dts==0);
    assert(mp4_session_read(s,0,&seek_packet)==MP4_SESSION_OK);view(seek_packet,0);mp4_packet_release(&seek_packet);
    assert(mp4_session_reset(s,1)==MP4_SESSION_INVALID);
    assert(mp4_session_reset(s,0)==MP4_SESSION_OK);
    Mp4Packet *again=NULL;assert(mp4_session_read(s,0,&again)==MP4_SESSION_OK);view(again,0);mp4_packet_release(&again);
    f.close_error=-1;
    assert(mp4_session_close(&s)==MP4_SESSION_IO_ERROR && !s && f.closes==1);
    view(first,0);view(second,1);
    assert(atomic_load(&m.allocated)>atomic_load(&m.freed));
    mp4_packet_release(&first);mp4_packet_release(&second);mp4_packet_release(&second);mp4_packet_release(NULL);
    assert(mp4_session_close(&s)==MP4_SESSION_INVALID && f.closes==1);balance(&m);
}
typedef struct {Mp4Packet **packets;unsigned first,last;} Releases;
static void *release_worker(void *object)
{
    Releases *r=object;for(unsigned i=r->first;i<r->last;++i)mp4_packet_release(&r->packets[i]);return NULL;
}
static void concurrent_releases(void)
{
    for(unsigned run=0;run<12;++run) {
        File f;init(&f);Memory m={0};Mp4Session *s=NULL;Mp4Packet *packets[64]={0};
        assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
        for(unsigned i=0;i<64;++i) {
            assert(mp4_session_reset(s,0)==MP4_SESSION_OK);
            assert(mp4_session_read(s,0,&packets[i])==MP4_SESSION_OK);
        }
        Mp4Packet *p=(void *)1;
        assert(mp4_session_read(s,0,&p)==MP4_SESSION_LIMIT && p==(void *)1);
        mp4_packet_release(&packets[0]);
        assert(mp4_session_read(s,0,&packets[0])==MP4_SESSION_OK);view(packets[0],1);
        Releases a={packets,0,32},b={packets,32,64};pthread_t one,two;
        assert(!pthread_create(&one,NULL,release_worker,&a) && !pthread_create(&two,NULL,release_worker,&b));
        assert(mp4_session_close(&s)==MP4_SESSION_OK && !s && f.closes==1);
        assert(!pthread_join(one,NULL) && !pthread_join(two,NULL));balance(&m);
    }
}
static void store32(unsigned char *p,uint32_t n) {p[0]=n>>24;p[1]=n>>16;p[2]=n>>8;p[3]=n;}
typedef struct {const unsigned char *file,*config;size_t size,config_size;uint32_t payload;} CodecCase;
static const CodecCase codec_cases[]={
    {codec_avc,config_avc,sizeof(codec_avc),sizeof(config_avc),CODEC_AVC_PAYLOAD},
    {codec_audio,config_audio,sizeof(codec_audio),sizeof(config_audio),CODEC_AUDIO_PAYLOAD},
    {codec_audio_nodsi,config_audio_nodsi,sizeof(codec_audio_nodsi),0,CODEC_AUDIO_NODSI_PAYLOAD}
};
static void codec_init(File *f,unsigned index)
{
    init(f);const CodecCase *c=&codec_cases[index];assert(c->size<=sizeof(f->data));
    memcpy(f->data,c->file,c->size);f->size=c->size;f->payload_start=c->payload;
}
typedef struct {Mp4CodecConfig **configs;unsigned first,last;} CodecReleases;
static void *codec_release_worker(void *object)
{
    CodecReleases *r=object;for(unsigned i=r->first;i<r->last;++i)mp4_codec_config_release(&r->configs[i]);return NULL;
}
static void codec_tests(void)
{
    File f;init(&f);Memory m={0};Mp4Session *s=NULL;Mp4CodecConfig *invalid=(void *)1;
    assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
    assert(mp4_session_codec_config(s,0,1,&invalid)==MP4_SESSION_UNSUPPORTED && invalid==(void *)1);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);balance(&m);
    for(unsigned index=0;index<3;++index) {
        codec_init(&f,index);memset(&m,0,sizeof(m));const CodecCase *c=&codec_cases[index];
        assert(open_file(&f,&m,&s)==MP4_SESSION_OK);f.recursive=true;f.owner=&s;
        for(unsigned bad=0;bad<3;++bad) {
            assert(mp4_session_codec_config(s,bad==2?1:0,bad==0?0:bad==1?2:1,&invalid)==MP4_SESSION_INVALID && invalid==(void *)1);
        }
        Mp4CodecConfig *configs[63]={0};
        assert(mp4_session_codec_config(s,0,1,&configs[0])==MP4_SESSION_OK);
        Mp4CodecView v;assert(mp4_codec_config_view(configs[0],&v));
        assert(v.track==0 && v.description_index==1 && v.size==c->config_size && !memcmp(v.data,c->config,v.size));
        if(!index)assert(v.kind==MP4_CODEC_AVC && v.metadata.avc.width==320 && v.metadata.avc.height==240 && v.metadata.avc.nal_length_size==4);
        else assert(v.kind==MP4_CODEC_MPEG4_AUDIO && v.metadata.audio.channels==2 && v.metadata.audio.object_type==(index==1?0x40:0x6b));
        m.fail=atomic_load(&m.attempts)+1;
        assert(mp4_session_codec_config(s,0,1,&invalid)==MP4_SESSION_MEMORY && invalid==(void *)1);m.fail=0;
        m.misalign=true;assert(mp4_session_codec_config(s,0,1,&invalid)==MP4_SESSION_MEMORY && invalid==(void *)1);m.misalign=false;
        if(v.size) {
            f.fail_offset=index?v.metadata.audio.data_offset:v.metadata.avc.data_offset;f.fail_config=true;
            assert(mp4_session_codec_config(s,0,1,&invalid)==MP4_SESSION_IO_ERROR && invalid==(void *)1);f.fail_config=false;
        }
        Mp4Packet *packets[2]={0};assert(mp4_session_read(s,0,&packets[0])==MP4_SESSION_OK);view(packets[0],0);
        for(unsigned i=1;i<63;++i)assert(mp4_session_codec_config(s,0,1,&configs[i])==MP4_SESSION_OK);
        assert(mp4_session_codec_config(s,0,1,&invalid)==MP4_SESSION_LIMIT && invalid==(void *)1);
        mp4_codec_config_release(&configs[1]);assert(mp4_session_codec_config(s,0,1,&configs[1])==MP4_SESSION_OK);
        Mp4Packet *next=(void *)1;assert(mp4_session_read(s,0,&next)==MP4_SESSION_LIMIT && next==(void *)1);
        mp4_codec_config_release(&configs[2]);assert(mp4_session_read(s,0,&packets[1])==MP4_SESSION_OK);view(packets[1],1);
        /* Immutable copies remain while release threads race a failed close. */
        f.close_error=-1;CodecReleases a={configs,1,32},b={configs,32,63};pthread_t one,two;
        assert(!pthread_create(&one,NULL,codec_release_worker,&a) && !pthread_create(&two,NULL,codec_release_worker,&b));
        assert(mp4_session_close(&s)==MP4_SESSION_IO_ERROR && !s && f.closes==1);
        memset(f.data,0,sizeof(f.data));
        assert(!pthread_join(one,NULL) && !pthread_join(two,NULL));
        assert(mp4_codec_config_view(configs[0],&v) && v.size==c->config_size && !memcmp(v.data,c->config,v.size));
        view(packets[0],0);view(packets[1],1);mp4_packet_release(&packets[0]);mp4_packet_release(&packets[1]);
        mp4_codec_config_release(&configs[0]);mp4_codec_config_release(&configs[0]);mp4_codec_config_release(NULL);balance(&m);
    }
    /* Real aggregate bytes: two 8-MiB packets fit only after a held 2-byte
     * audio config is released. Failure must leave the second cursor intact. */
    codec_init(&f,1);memset(&m,0,sizeof(m));f.fast=true;
    store32(f.data+CODEC_AUDIO_SIZES,8u<<20);store32(f.data+CODEC_AUDIO_SIZES+4,8u<<20);
    f.size=CODEC_AUDIO_PAYLOAD+(16u<<20);store32(f.data+CODEC_AUDIO_PAYLOAD-8,(uint32_t)(f.size-CODEC_AUDIO_PAYLOAD+8));
    assert(open_file(&f,&m,&s)==MP4_SESSION_OK);Mp4CodecConfig *config=NULL;
    assert(mp4_session_codec_config(s,0,1,&config)==MP4_SESSION_OK);Mp4Packet *large[2]={0};
    assert(mp4_session_read(s,0,&large[0])==MP4_SESSION_OK);
    assert(mp4_session_read(s,0,&large[1])==MP4_SESSION_LIMIT && !large[1]);
    mp4_codec_config_release(&config);assert(mp4_session_read(s,0,&large[1])==MP4_SESSION_OK);
    Mp4PacketView pv;assert(mp4_packet_view(large[1],&pv) && pv.sample.dts==10 && pv.sample.offset==CODEC_AUDIO_PAYLOAD+(8u<<20));
    assert(mp4_session_codec_config(s,0,1,&invalid)==MP4_SESSION_LIMIT && invalid==(void *)1);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);mp4_packet_release(&large[0]);mp4_packet_release(&large[1]);balance(&m);
}
typedef struct {FILE *stream;} RealSource;
static void reposition_tests(void)
{
    File f;init(&f);memcpy(f.data,fixture_tracks2,sizeof(fixture_tracks2));f.size=sizeof(fixture_tracks2);f.payload_start=FIXTURE_TRACKS2_PAYLOAD;
    Memory m={0};Mp4Session *s=NULL;assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
    f.owner=&s;f.recursive=true;
    uint32_t indices[MP4_MAX_TRACKS]={0},index=123;
    assert(mp4_session_sample_index(s,0,&index) && index==0);
    assert(!mp4_session_sample_index(s,2,&index) && index==0);
    assert(mp4_session_find_sync(s,0,0,MP4_SYNC_AFTER,&index)==MP4_SESSION_OK && index==1);
    unsigned reads=f.reads;
    assert(mp4_session_reposition(s,0,NULL)==MP4_SESSION_OK && f.reads==reads);
    assert(mp4_session_reposition(s,4,indices)==MP4_SESSION_INVALID && f.reads==reads);
    assert(mp4_session_reposition(s,1,NULL)==MP4_SESSION_INVALID && f.reads==reads);
    indices[1]=3;assert(mp4_session_reposition(s,3,indices)==MP4_SESSION_INVALID && f.reads==reads);
    indices[1]=1;f.reads=0;f.mutate_indices=indices;
    assert(mp4_session_reposition(s,3,indices)==MP4_SESSION_OK && !f.payload_reads);
    f.mutate_indices=NULL;assert(indices[1]==2 && mp4_session_sample_index(s,1,&index) && index==1);indices[1]=1;
    unsigned calls=f.reads;assert(calls>1);
    Mp4Packet *held=NULL;
    for(unsigned n=1;n<=calls;++n) {
        assert(mp4_session_reset(s,0)==MP4_SESSION_OK && mp4_session_reset(s,1)==MP4_SESSION_OK);
        Mp4Packet *packet=NULL;assert(mp4_session_read(s,0,&packet)==MP4_SESSION_OK);view(packet,0);
        if(!held)held=packet;else mp4_packet_release(&packet);
        Mp4Sample a,b;assert(mp4_session_peek(s,0,&a)==MP4_SESSION_OK && a.dts==10);
        assert(mp4_session_peek(s,1,&b)==MP4_SESSION_OK && !b.dts);
        unsigned payload_reads=f.payload_reads;
        f.reads=0;f.fail_read=n;
        assert(mp4_session_reposition(s,3,indices)==MP4_SESSION_IO_ERROR);
        f.fail_read=0;assert(f.payload_reads==payload_reads);
        assert(mp4_session_sample_index(s,0,&index) && index==1);
        assert(mp4_session_sample_index(s,1,&index) && index==0);
        reads=f.reads;Mp4Sample again;
        assert(mp4_session_peek(s,0,&again)==MP4_SESSION_OK && again.offset==a.offset && again.dts==a.dts);
        assert(mp4_session_peek(s,1,&again)==MP4_SESSION_OK && again.offset==b.offset && again.dts==b.dts && f.reads==reads);
    }
    assert(mp4_session_reposition(s,3,indices)==MP4_SESSION_OK);
    assert(mp4_session_sample_index(s,0,&index) && index==0);
    assert(mp4_session_sample_index(s,1,&index) && index==1);
    Mp4Packet *packet=NULL;assert(mp4_session_read(s,0,&packet)==MP4_SESSION_OK);view(packet,0);mp4_packet_release(&packet);
    assert(mp4_session_read(s,1,&packet)==MP4_SESSION_OK);view_track(packet,1,1);mp4_packet_release(&packet);
    assert(mp4_session_reset(s,1)==MP4_SESSION_OK);Mp4Sample other;
    assert(mp4_session_peek(s,1,&other)==MP4_SESSION_OK);
    indices[0]=2;assert(mp4_session_reposition(s,1,indices)==MP4_SESSION_OK);
    assert(mp4_session_sample_index(s,0,&index) && index==2);
    assert(mp4_session_peek(s,0,&other)==MP4_SESSION_END && mp4_session_sample_index(s,1,&index) && index==0);
    reads=f.reads;assert(mp4_session_peek(s,1,&other)==MP4_SESSION_OK && !other.dts && f.reads==reads);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);view(held,0);mp4_packet_release(&held);balance(&m);
    /* Exercise the highest track bit and full-width mask with actual 32-track
     * metadata, including an EOF cursor for every track. */
    init(&f);memcpy(f.data,fixture_tracks32,sizeof(fixture_tracks32));f.size=sizeof(fixture_tracks32);f.payload_start=FIXTURE_TRACKS32_PAYLOAD;
    assert(open_file(&f,&m,&s)==MP4_SESSION_OK);memset(indices,0,sizeof(indices));indices[31]=1;
    assert(mp4_session_reposition(s,UINT32_C(1)<<31,indices)==MP4_SESSION_OK);
    assert(mp4_session_sample_index(s,31,&index) && index==1 && mp4_session_sample_index(s,0,&index) && index==0);
    assert(mp4_session_read(s,31,&packet)==MP4_SESSION_OK);view_track(packet,1,31);mp4_packet_release(&packet);
    for(unsigned i=0;i<MP4_MAX_TRACKS;++i)indices[i]=2;
    assert(mp4_session_reposition(s,UINT32_MAX,indices)==MP4_SESSION_OK);
    for(unsigned i=0;i<MP4_MAX_TRACKS;++i)assert(mp4_session_sample_index(s,i,&index) && index==2 && mp4_session_peek(s,i,&other)==MP4_SESSION_END);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);balance(&m);
}
static int real_open(void *object,const char *path)
{
    RealSource *f=object;f->stream=fopen(path,"rb");return f->stream?0:-1;
}
static int real_close(void *object){RealSource *f=object;int result=fclose(f->stream);f->stream=NULL;return result;}
static uint64_t real_size(void *object)
{
    RealSource *f=object;if(fseeko(f->stream,0,SEEK_END))return 0;
    off_t size=ftello(f->stream);return size<0?0:(uint64_t)size;
}
static int real_read(void *object,uint8_t *out,uint64_t offset,uint32_t size)
{
    RealSource *f=object;if(offset>INT64_MAX || size>INT32_MAX || fseeko(f->stream,(off_t)offset,SEEK_SET))return -1;
    size_t n=fread(out,1,size,f->stream);return ferror(f->stream)?-1:(int)n;
}
static int real_configs(const char *path)
{
    RealSource f={0};SceAvPlayerFileReplacement io={&f,real_open,real_close,real_read,real_size};Mp4Session *s=NULL;
    assert(mp4_session_open(path,&io,NULL,&s)==MP4_SESSION_OK);const Mp4Movie *movie=mp4_session_movie(s);
    unsigned count=movie->track_count;assert(count<=MP4_MAX_TRACKS);Mp4CodecConfig *configs[MP4_MAX_TRACKS]={0};
    for(unsigned i=0;i<count;++i)assert(mp4_session_codec_config(s,i,1,&configs[i])==MP4_SESSION_OK);
    assert(mp4_session_close(&s)==MP4_SESSION_OK && !f.stream);
    for(unsigned i=0;i<count;++i) {
        Mp4CodecView v;assert(mp4_codec_config_view(configs[i],&v));
        printf("CONFIG %u %u %u %u ",i,(unsigned)v.kind,v.sample_entry,v.size);
        const unsigned char *data=v.data;for(unsigned j=0;j<v.size;++j)printf("%02x",data[j]);
        if(!v.size)printf("-");
        putchar('\n');mp4_codec_config_release(&configs[i]);
    }
    return 0;
}
static void enabled_track_tests(void)
{
    File f;Memory m={0};Mp4Session *s=NULL;unsigned headers[MP4_MAX_TRACKS],found=0;
    init(&f);memcpy(f.data,fixture_tracks32,sizeof(fixture_tracks32));f.size=sizeof(fixture_tracks32);f.payload_start=FIXTURE_TRACKS32_PAYLOAD;
    for(unsigned i=4;i+8<f.size;++i)if(!memcmp(f.data+i,"tkhd",4)) {assert(found<MP4_MAX_TRACKS);headers[found++]=i+4;}
    assert(found==MP4_MAX_TRACKS);
    for(unsigned i=0;i<found;++i)store32(f.data+headers[i],i==1 || i==31?1:2);
    SceAvPlayerFileReplacement io={&f,file_open,file_close,file_read,file_size};Mp4Allocator a={&m,memory_allocate,memory_free};
    assert(mp4_session_connect("owned",&io,&a,&s)==MP4_SESSION_OK);
    assert(mp4_session_prepare_enabled(s)==MP4_SESSION_OK);
    const Mp4Movie *movie=mp4_session_movie(s);assert(movie && movie->track_count==2 && movie->tracks[0].id==2 && movie->tracks[1].id==32);
    unsigned reads=f.reads;assert(mp4_session_prepare(s)==MP4_SESSION_INVALID && mp4_session_prepare_enabled(s)==MP4_SESSION_OK && f.reads==reads);
    Mp4Packet *packet=NULL;assert(mp4_session_read(s,1,&packet)==MP4_SESSION_OK);view_track(packet,0,1);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);view_track(packet,0,1);mp4_packet_release(&packet);balance(&m);
    for(unsigned i=0;i<found;++i)store32(f.data+headers[i],0);
    assert(mp4_session_connect("owned",&io,&a,&s)==MP4_SESSION_OK);
    assert(mp4_session_prepare_enabled(s)==MP4_SESSION_INVALID && !mp4_session_movie(s));
    assert(mp4_session_prepare(s)==MP4_SESSION_OK && mp4_session_movie(s)->track_count==32);
    assert(mp4_session_prepare_enabled(s)==MP4_SESSION_INVALID && mp4_session_close(&s)==MP4_SESSION_OK);balance(&m);
}
static void containing_file_tests(void)
{
    for (unsigned kind=0;kind<4;++kind) {
        File f;init(&f);Memory m={0};Mp4Session *s=NULL;
        /* Unknown media tag is accepted by the original guest provider; sample
         * offsets still point to the same owned bytes. Trailing garbage and
         * an overreported containing-file size must not trigger a root scan. */
        if(kind==1) store32(f.data+FIXTURE_MDAT+4,MP4_FOURCC('f','r','e','e'));
        if(kind==2) {memcpy(f.data+sizeof(fixture),"garbage!",8);f.size+=8;}
        if(kind==3) f.size=UINT64_C(0x100000000)+sizeof(fixture);
        SceAvPlayerFileReplacement io={&f,file_open,file_close,file_read,file_size};
        Mp4Allocator a={&m,memory_allocate,memory_free};
        assert(mp4_session_connect("owned",&io,&a,&s)==MP4_SESSION_OK);
        assert(mp4_session_prepare_enabled(s)==MP4_SESSION_OK);
        Mp4Packet *packet=NULL;
        assert(mp4_session_read(s,0,&packet)==MP4_SESSION_OK);view_track(packet,0,0);
        mp4_packet_release(&packet);assert(mp4_session_close(&s)==MP4_SESSION_OK);balance(&m);
        if(kind==2) assert(open_file(&f,&m,&s)==MP4_SESSION_INVALID && !s);
        balance(&m);
    }
}
int main(int argc,char **argv)
{
    if(argc==2)return real_configs(argv[1]);
    assert(argc==1);deferred_tests();preview_cache_tests();indexed_packet_tests();failure_tests();lifetime_tests();concurrent_releases();codec_tests();reposition_tests();enabled_track_tests();containing_file_tests();
    File f;init(&f);Memory m={0};Mp4Session *s=NULL;
    store32(f.data+FIXTURE_SIZES,(16u<<20)+1);
    f.size=FIXTURE_PAYLOAD+(16u<<20)+1+5;store32(f.data+FIXTURE_MDAT,(uint32_t)(f.size-FIXTURE_MDAT));
    assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
    Mp4Packet *p=(void *)1;
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_LIMIT && p==(void *)1 && !f.payload_reads);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);balance(&m);
    init(&f);f.fast=true;
    store32(f.data+FIXTURE_SIZES,8u<<20);store32(f.data+FIXTURE_SIZES+4,8u<<20);
    f.size=FIXTURE_PAYLOAD+(16u<<20);store32(f.data+FIXTURE_MDAT,(uint32_t)(f.size-FIXTURE_MDAT));
    Mp4Packet *large[2]={0};
    assert(open_file(&f,&m,&s)==MP4_SESSION_OK);
    assert(mp4_session_read(s,0,&large[0])==MP4_SESSION_OK && mp4_session_read(s,0,&large[1])==MP4_SESSION_OK);
    assert(mp4_session_reset(s,0)==MP4_SESSION_OK);p=(void *)1;
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_LIMIT && p==(void *)1);
    mp4_packet_release(&large[0]);
    assert(mp4_session_read(s,0,&large[0])==MP4_SESSION_OK);
    Mp4PacketView v;assert(mp4_packet_view(large[0],&v) && v.sample.offset==FIXTURE_PAYLOAD && v.sample.dts==0);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);
    mp4_packet_release(&large[0]);mp4_packet_release(&large[1]);balance(&m);
    init(&f);assert(open_file(&f,NULL,&s)==MP4_SESSION_OK);
    assert(mp4_session_read(s,0,&p)==MP4_SESSION_OK);view(p,0);
    assert(mp4_session_close(&s)==MP4_SESSION_OK);view(p,0);mp4_packet_release(&p);
    puts("MP4 sessions and retained packet ownership: PASS");return 0;
}
