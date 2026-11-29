#include <assert.h>
#include <stdbool.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static bool fail_window_allocation;
static void *input_malloc(size_t size) {return fail_window_allocation && size==65536?NULL:malloc(size);}
#define malloc input_malloc
#include "../../source/mp4_input.c"
#undef malloc
static bool windows_empty(const Mp4Input *input)
{for(unsigned i=0;i<MP4_READ_WINDOWS;++i)if(input->windows[i].size)return false;return true;}
static bool windows_unallocated(const Mp4Input *input)
{for(unsigned i=0;i<MP4_READ_WINDOWS;++i)if(input->windows[i].data)return false;return true;}

typedef struct {
    Mp4Input input;
    Mp4ReadControl *control;
    uint64_t size;
    unsigned reads,limit,fail_at;
    int fault,action;
    pthread_t owner;
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    bool block,entered,released;
} Source;
static unsigned char byte_at(uint64_t offset) {return (unsigned char)(offset*17u^(offset>>32));}
static int open_source(void *object,const char *path) {(void)object;(void)path;return 0;}
static int close_source(void *object) {(void)object;return 0;}
static uint64_t size_source(void *object) {return ((Source *)object)->size;}
static int read_source(void *object,uint8_t *data,uint64_t offset,uint32_t size)
{
    Source *s=object;assert(pthread_equal(s->owner,pthread_self()));++s->reads;
    assert(size && offset<=s->size && size<=s->size-offset);
    assert(mp4_input_close(&s->input)==MP4_INPUT_BUSY);
    if(s->action==1) {s->action=0;mp4_read_control_pause(s->control);}
    if(s->action==2) {s->action=0;mp4_read_control_stop(s->control);}
    if(s->block) {
        assert(!pthread_mutex_lock(&s->mutex));s->entered=true;
        assert(!pthread_cond_broadcast(&s->condition));
        while(!s->released)assert(!pthread_cond_wait(&s->condition,&s->mutex));
        assert(!pthread_mutex_unlock(&s->mutex));
    }
    if(s->fail_at && s->reads==s->fail_at)return s->fault;
    if(s->limit && size>s->limit)size=s->limit;
    for(unsigned i=0;i<size;++i)data[i]=byte_at(offset+i);
    return (int)size;
}
static void setup(Source *s,const char *path)
{
    memset(s,0,sizeof(*s));s->size=UINT64_C(0x100040123);s->owner=pthread_self();
    s->control=mp4_read_control_create();assert(s->control);
    assert(!pthread_mutex_init(&s->mutex,NULL));assert(!pthread_cond_init(&s->condition,NULL));
    SceAvPlayerFileReplacement callbacks={s,open_source,close_source,read_source,size_source};
    assert(mp4_input_open_controlled(&s->input,path,&callbacks,s->control)==MP4_INPUT_OK);
    assert(!s->reads && windows_unallocated(&s->input));
}
static void finish(Source *s)
{
    assert(mp4_input_close(&s->input)==MP4_INPUT_OK);
    assert(windows_unallocated(&s->input) && !s->input.control);
    mp4_read_control_destroy(s->control);
    assert(!pthread_cond_destroy(&s->condition));assert(!pthread_mutex_destroy(&s->mutex));
}
static bool read_bytes(Source *s,uint64_t offset,unsigned size)
{
    unsigned char bytes[65538];assert(size<=65536);memset(bytes,0xa5,sizeof(bytes));
    bool ok=s->input.reader.read_at(&s->input,offset,bytes+1,size);
    assert(bytes[0]==0xa5 && bytes[size+1]==0xa5);
    if(ok)for(unsigned i=0;i<size;++i)assert(bytes[i+1]==byte_at(offset+i));
    return ok;
}
static void windows(void)
{
    Source s;setup(&s,"owned");
    for(unsigned i=0;i<1000;++i)assert(read_bytes(&s,i*13,8));
    assert(s.reads==1);printf("MP4 cache: 1000 small reads use %u source callback\n",s.reads);
    assert(read_bytes(&s,65530,16) && s.reads==2);
    assert(read_bytes(&s,UINT64_C(0xffffffff),8) && s.reads==4);
    assert(read_bytes(&s,s.size-8,8) && s.reads==5 && s.input.windows[0].size==0x123);
    unsigned reads=s.reads;
    assert(!read_bytes(&s,s.size-1,2) && s.reads==reads);
    assert(read_bytes(&s,s.size,0) && s.reads==reads);
    mp4_read_control_pause(s.control);
    assert(read_bytes(&s,9,8) && read_bytes(&s,10,8) && s.reads==reads+2 && windows_empty(&s.input));
    mp4_read_control_resume(s.control);assert(read_bytes(&s,9,8) && s.reads==reads+3);
    mp4_read_control_stop(s.control);assert(read_bytes(&s,10,8) && s.reads==reads+3);
    assert(!read_bytes(&s,65536,8) && s.reads==reads+3);
    mp4_read_control_pause(s.control);assert(read_bytes(&s,65536,8) && s.reads==reads+4);
    mp4_read_control_resume(s.control);assert(!read_bytes(&s,65536,8) && s.reads==reads+4);
    assert(read_bytes(&s,65536,65536) && s.reads==reads+5); /* large reads bypass stop */
    finish(&s);
    setup(&s,"https://owned");mp4_read_control_stop(s.control);
    assert(read_bytes(&s,0,8) && read_bytes(&s,0,8) && s.reads==2 && windows_unallocated(&s.input));finish(&s);
    setup(&s,"owned");assert(read_bytes(&s,0,65535) && s.reads==1);
    assert(read_bytes(&s,0,65536) && s.reads==2);finish(&s);
}
static void faults(void)
{
    Source s;
    for(unsigned kind=0;kind<3;++kind) {
        setup(&s,"owned");s.limit=4096;s.fail_at=2;s.fault=kind==0?-1:kind==1?0:65537;
        assert(!read_bytes(&s,0,8) && s.reads==2 && windows_empty(&s.input));
        s.fail_at=0;assert(read_bytes(&s,0,8) && s.reads==18);finish(&s);
    }
    setup(&s,"owned");s.action=1;
    assert(read_bytes(&s,200,8) && s.reads==2 && windows_empty(&s.input));
    mp4_read_control_resume(s.control);assert(read_bytes(&s,200,8) && s.reads==3);finish(&s);
    setup(&s,"owned");s.action=2;
    assert(!read_bytes(&s,200,8) && s.reads==1 && windows_empty(&s.input));
    mp4_read_control_resume(s.control);assert(!read_bytes(&s,200,8) && s.reads==1);finish(&s);
    setup(&s,"owned");mp4_read_control_stop(s.control);
    assert(!read_bytes(&s,0,8) && !s.reads);finish(&s);
}
static void interleaved_windows(void)
{
    Source s;setup(&s,"owned");
    /* Sample tables, audio and video payload in distant windows: one-window
     * read-ahead required 3000 callbacks for these same 3000 small reads. */
    for(unsigned n=0;n<1000;++n)for(unsigned region=0;region<3;++region)
        assert(read_bytes(&s,(uint64_t)region*4*65536+n*13,8));
    assert(s.reads==3);
    printf("MP4 interleaved cache: 3000 metadata/payload reads use %u callbacks\n",s.reads);
    assert(read_bytes(&s,12*65536,8) && s.reads==4);
    assert(read_bytes(&s,0,8) && s.reads==4); /* Promote the oldest ready window. */
    assert(read_bytes(&s,16*65536,8) && s.reads==5);
    assert(read_bytes(&s,8*65536,8) && s.reads==5);
    assert(read_bytes(&s,4*65536,8) && s.reads==6); /* Least recently used evicted. */
    mp4_read_control_pause(s.control);mp4_read_control_resume(s.control);
    assert(read_bytes(&s,0,8) && s.reads==7); /* Epoch invalidates every window. */
    mp4_read_control_stop(s.control);
    assert(read_bytes(&s,0,8) && s.reads==7);
    assert(!read_bytes(&s,4*65536,8) && s.reads==7);finish(&s);

    setup(&s,"owned");assert(read_bytes(&s,0,8));
    fail_window_allocation=true;
    for(unsigned n=1;n<=6;++n)assert(read_bytes(&s,n*65536,8));
    assert(s.reads==7); /* Existing storage is reused under allocation pressure. */
    fail_window_allocation=false;finish(&s);
    setup(&s,"owned");fail_window_allocation=true;
    assert(!read_bytes(&s,0,8) && !s.reads);
    fail_window_allocation=false;assert(read_bytes(&s,0,8));finish(&s);

    setup(&s,"owned");assert(read_bytes(&s,0,8) && read_bytes(&s,65536,8));
    s.limit=4096;s.fail_at=s.reads+2;s.fault=-1;
    assert(!read_bytes(&s,2*65536,8) && s.reads==4);
    assert(read_bytes(&s,0,8) && read_bytes(&s,65536,8) && s.reads==4);
    s.fail_at=0;s.limit=0;
    assert(read_bytes(&s,2*65536,8) && s.reads==5);finish(&s);
}
static void *read_thread(void *object)
{
    Source *s=object;s->owner=pthread_self();assert(!read_bytes(s,0,8));return NULL;
}
static void concurrent_stop(void)
{
    Source s;setup(&s,"owned");s.block=true;pthread_t thread;
    assert(!pthread_create(&thread,NULL,read_thread,&s));
    assert(!pthread_mutex_lock(&s.mutex));
    while(!s.entered)assert(!pthread_cond_wait(&s.condition,&s.mutex));
    mp4_read_control_stop(s.control); /* must return while the callback is blocked */
    s.released=true;assert(!pthread_cond_broadcast(&s.condition));assert(!pthread_mutex_unlock(&s.mutex));
    assert(!pthread_join(thread,NULL));assert(s.reads==1 && windows_empty(&s.input));finish(&s);
}
int main(void)
{
    windows();faults();interleaved_windows();concurrent_stop();puts("MP4 controlled input: PASS");return 0;
}
