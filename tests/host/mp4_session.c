#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_input.c"
#include "../../source/mp4_session.c"
#include "mp4_session_fixture.h"

typedef struct {atomic_uint attempts,allocated,freed;unsigned fail;bool misalign;} Memory;
typedef struct {
    unsigned char data[sizeof(fixture)+16];uint64_t size;
    unsigned opens,closes,payload_reads;int open_error,close_error;
    bool fail_all,fail_payload,recursive,fast;Mp4Session **owner;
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
    assert(mp4_session_reset(*f->owner,0)==MP4_SESSION_BUSY);
    Mp4Packet *p=NULL;assert(mp4_session_read(*f->owner,0,&p)==MP4_SESSION_BUSY && !p);
    assert(!mp4_session_movie(*f->owner));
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
    File *f=object;recurse(f);
    assert(offset<=f->size && size<=f->size-offset);
    if(f->fail_all)return -1;
    if(offset>=FIXTURE_PAYLOAD) {++f->payload_reads;if(f->fail_payload)return 0;}
    uint32_t n=f->fast?size:size>7?7:size;
    memset(data,0x47,n);
    if(offset<sizeof(f->data)) {
        size_t present=sizeof(f->data)-(size_t)offset;
        if(present>n)present=n;
        memcpy(data,f->data+(size_t)offset,present);
    }
    return (int)n;
}
static void init(File *f) {memset(f,0,sizeof(*f));memcpy(f->data,fixture,sizeof(fixture));f->size=sizeof(fixture);}
static Mp4SessionResult open_file(File *f,Memory *m,Mp4Session **out)
{
    SceAvPlayerFileReplacement io={f,file_open,file_close,file_read,file_size};
    Mp4Allocator a={m,memory_allocate,memory_free};
    return mp4_session_open("owned",&io,m?&a:NULL,out);
}
static Mp4PacketView view(Mp4Packet *p,unsigned index)
{
    Mp4PacketView v;assert(mp4_packet_view(p,&v));
    assert(v.track==0 && v.sample.size==(index?5u:3u) && v.sample.dts==index*10u && v.sample.pts==(int)index*10-2);
    assert(!memcmp(v.data,index?"BYTES":"ONE",v.sample.size));return v;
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
    Mp4Packet *first=NULL,*second=(void *)1;
    assert(mp4_session_read(s,0,&first)==MP4_SESSION_OK);view(first,0);
    f.fail_payload=true;
    assert(mp4_session_read(s,0,&second)==MP4_SESSION_IO_ERROR && second==(void *)1);
    f.fail_payload=false;
    assert(mp4_session_read(s,0,&second)==MP4_SESSION_OK);view(second,1);
    Mp4Packet *end=(void *)1;
    assert(mp4_session_read(s,0,&end)==MP4_SESSION_END && end==(void *)1);
    assert(mp4_session_read(s,0,&end)==MP4_SESSION_END && end==(void *)1);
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
int main(void)
{
    failure_tests();lifetime_tests();concurrent_releases();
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
