#define _POSIX_C_SOURCE 200809L
#define TEST_THREADED_MUTEX
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "guest_memory_host.c"
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_input.c"
#include "../../source/mp4_avc.c"
#include "../../source/mp4_audio.c"
#include "../../source/mp4_time.c"
#include "../../source/mp4_session.c"
#include "../../source/modules/SceMp4.c"
#include "../../source/module.c"
#include "mp4_session_fixture.h"
#include "mp4_provider_time_vectors.h"
static unsigned default_opens,default_closes;static bool default_bad,default_failed;
static bool descriptors[1024];
void media_probe_record(const char *format,...){(void)format;}
SceUID sceIoOpen(const char *path,int flags,SceMode mode)
{
    (void)mode;assert(!strcmp(path,"owned") && flags==SCE_O_RDONLY);
    if(default_failed)return -1;
    unsigned fd=100+(++default_opens);assert(fd<1024);descriptors[fd]=true;return (SceUID)fd;
}
int sceIoClose(SceUID fd)
{
    assert(fd>=100 && fd<1024 && descriptors[fd]);descriptors[fd]=false;++default_closes;return 0;
}
int sceIoPread(SceUID fd,void *data,SceSize size,SceOff offset)
{
    assert(fd>=100 && fd<1024 && descriptors[fd] && offset>=0 && (uint64_t)offset<=sizeof(fixture) && size<=sizeof(fixture)-(uint64_t)offset);
    if(default_bad)return -1;
    memcpy(data,fixture+(size_t)offset,size);return (int)size;
}
int sceIoGetstatByFd(SceUID fd,SceIoStat *info)
{
    assert(fd>=100 && fd<1024 && descriptors[fd]);memset(info,0,sizeof(*info));info->st_size=sizeof(fixture);return 0;
}
typedef struct {
    atomic_uint opens,closes,reads,allocations,frees;
    bool bad_allocation,readonly_allocation,failed_open,failed_close,reenter,mutate,close_on_read,close_on_allocate;
    unsigned busy_closes;
    const unsigned char *data;pthread_barrier_t *gate;atomic_bool blocked;
    uint32_t handle;SceAvPlayerFileReplacement *original;
} Source;
static int source_open(void *object,const char *path)
{
    Source *s=object;assert(!strcmp(path,"owned"));atomic_fetch_add(&s->opens,1);
    if(s->mutate)s->original->readOffset=NULL;
    if(s->reenter) {
        assert(SceMp4_finish()<0);
        uint32_t nested=sceMp4OpenFile("owned",NULL,NULL,0,0,0,0);assert(nested && !sceMp4CloseFile(nested));
    }
    return s->failed_open?-1:0;
}
static int source_close(void *object)
{
    Source *s=object;atomic_fetch_add(&s->closes,1);
    if(s->reenter) {assert(sceMp4CloseFile(s->handle)<0 && SceMp4_finish()<0);}
    return s->failed_close?-1:0;
}
static int source_read(void *object,uint8_t *data,uint64_t offset,uint32_t size)
{
    Source *s=object;atomic_fetch_add(&s->reads,1);
    if(s->gate && !atomic_exchange(&s->blocked,true)) {
        (void)pthread_barrier_wait(s->gate);(void)pthread_barrier_wait(s->gate);
    }
    if(s->close_on_read){assert(sceMp4CloseFile(s->handle)<0 && SceMp4_finish()<0);++s->busy_closes;}
    assert(offset<=sizeof(fixture) && size<=sizeof(fixture)-offset);
    unsigned n=size>5?5:size;memcpy(data,(s->data?s->data:fixture)+(size_t)offset,n);return (int)n;
}
static uint64_t source_size(void *object){(void)object;return sizeof(fixture);}
static void *source_allocate(void *object,uint32_t alignment,uint32_t size)
{
    Source *s=object;assert(alignment<=_Alignof(max_align_t));
    if(s->close_on_allocate){assert(sceMp4CloseFile(s->handle)<0 && SceMp4_finish()<0);++s->busy_closes;}
    if(s->bad_allocation)return (void *)1;
    if(s->readonly_allocation)return (void *)fixture;
    void *p=malloc(size);if(p)atomic_fetch_add(&s->allocations,1);return p;
}
static void source_free(void *object,void *data)
{
    Source *s=object;atomic_fetch_add(&s->frees,1);free(data);
}
static SceAvPlayerFileReplacement io_for(Source *s){return (SceAvPlayerFileReplacement){s,source_open,source_close,source_read,source_size};}
static Mp4Allocator allocator_for(Source *s){return (Mp4Allocator){s,source_allocate,source_free};}
static Mp4File *file_for(uint32_t h)
{
    for(unsigned i=0;i<MP4_FILES;++i)if(files[i].state==LIVE && files[i].handle==h)return files[i].file;
    assert(0);return NULL;
}
static void *parallel(void *object)
{
    Source *s=object;SceAvPlayerFileReplacement io=io_for(s);Mp4Allocator a=allocator_for(s);
    for(unsigned i=0;i<6;++i) {
        uint32_t h=sceMp4OpenFile("owned",&io,&a,0,0,0,0);
        assert(h && !sceMp4CloseFile(h));
    }
    return NULL;
}
static void *start_parallel(void *object)
{
    Source *s=object;uint32_t count=0;uint64_t duration=0;
    assert(!sceMp4StartFileStreaming(s->handle,&count,&duration) && count==1 && duration==200);return NULL;
}
static void start_race_test(void)
{
    Source s={0};SceAvPlayerFileReplacement io=io_for(&s);Mp4Allocator a=allocator_for(&s);
    s.handle=sceMp4OpenFile("owned",&io,&a,0,0,0,0);assert(s.handle);
    pthread_barrier_t gate;assert(!pthread_barrier_init(&gate,NULL,2));s.gate=&gate;
    pthread_t thread;assert(!pthread_create(&thread,NULL,start_parallel,&s));
    (void)pthread_barrier_wait(&gate);
    uint32_t count=0xabcdef12;uint64_t duration=0xabcdef1234567890;
    assert(sceMp4CloseFile(s.handle)<0 && !s.closes && !s.frees && SceMp4_finish()<0);
    assert(sceMp4StartFileStreaming(s.handle,&count,&duration)<0 && count==0xabcdef12 && duration==UINT64_C(0xabcdef1234567890));
    (void)pthread_barrier_wait(&gate);assert(!pthread_join(thread,NULL));
    assert(!sceMp4CloseFile(s.handle) && s.closes==1 && s.allocations==s.frees && !SceMp4_finish());
    assert(!pthread_barrier_destroy(&gate));
}
static void start_duration_tests(void)
{
    /* Numerical observations from bounded provider-constructor execution;
     * no provider instructions or data are embedded in this test. */
    const uint32_t vectors[][3]={{1000,20,200},{1000,1000,10000},{30000,3003,1001},{44100,1024,232}};
    unsigned char copy[sizeof(fixture)];size_t mvhd=0;
    for(size_t i=4;i+20<sizeof(fixture);++i)if(!memcmp(fixture+i,"mvhd",4)) {mvhd=i+4;break;}
    assert(mvhd);
    for(unsigned i=0;i<sizeof(vectors)/sizeof(*vectors);++i) {
        memcpy(copy,fixture,sizeof(copy));
        for(unsigned j=0;j<2;++j)for(unsigned byte=0;byte<4;++byte)
            copy[mvhd+12+j*4+byte]=(unsigned char)(vectors[i][j]>>(24-byte*8));
        Source s={.data=copy};SceAvPlayerFileReplacement io=io_for(&s);
        uint32_t h=sceMp4OpenFile("owned",&io,NULL,0,0,0,0),count=0;uint64_t duration=0;assert(h);
        assert(!sceMp4StartFileStreaming(h,&count,&duration) && count==1 && duration==vectors[i][2]);
        assert(!sceMp4CloseFile(h) && s.closes==1);
    }
}
static void release_record_tests(uint32_t stale)
{
    __typeof__(&sceMp4ReleaseBuffer) release=module_get_func_export(0x8feacabd,0x7b4832fe);
    assert(release==sceMp4ReleaseBuffer);
    __typeof__(&sceMp4PTSToTime) pts_to_time=module_get_func_export(0x8feacabd,0xa7c09746);
    __typeof__(&sceMp4TimeToPTS) time_to_pts=module_get_func_export(0x8feacabd,0x6b69f900);
    assert(pts_to_time==sceMp4PTSToTime && time_to_pts==sceMp4TimeToPTS);
    for(unsigned i=0;i<sizeof(provider_time_vectors)/sizeof(*provider_time_vectors);++i) {
        assert(pts_to_time(provider_time_vectors[i].input)==provider_time_vectors[i].pts_to_time);
        assert(time_to_pts(provider_time_vectors[i].input)==provider_time_vectors[i].time_to_pts);
    }
    const uint32_t unsupported[]={0x94e1305d,0xefe299c9,0xa870587f};
    for(unsigned i=0;i<3;++i) {
        int (*function)(void)=module_get_func_export(0x8feacabd,unsupported[i]);
        assert(function && function()==-1 && !SceMp4_finish());
    }
    struct {uint32_t before,unit[6],after;} record;
    const uint32_t handles[]={0,stale,UINT32_MAX};
    for(unsigned i=0;i<3;++i) {
        memset(&record,0xa5,sizeof(record));release(handles[i],record.unit);
        assert(record.before==0xa5a5a5a5 && record.after==0xa5a5a5a5);
        for(unsigned j=0;j<6;++j)assert(record.unit[j]==(j<3?0:UINT32_C(0xa5a5a5a5)));
    }
    release(stale,NULL);release(stale,(void *)1);release(stale,(void *)fixture);
    /* A partially writable prefix must not be partially zeroed. */
    long page_size=sysconf(_SC_PAGESIZE);assert(page_size>0);size_t page=(size_t)page_size;
    unsigned char *pages=NULL;assert(!posix_memalign((void **)&pages,page,page*2));memset(pages,0xa5,page*2);
    assert(!mprotect(pages+page,page,PROT_NONE));release(stale,pages+page-8);
    for(unsigned i=0;i<8;++i)assert(pages[page-8+i]==0xa5);
    assert(!mprotect(pages+page,page,PROT_READ|PROT_WRITE));
    for(unsigned i=0;i<12;++i)assert(pages[page-8+i]==0xa5);
    free(pages);
}
int main(void)
{
    assert(sizeof(fixture_fragmented)==sizeof(fixture)+8);
    __typeof__(&sceMp4OpenFile) opened=module_get_func_export(0x8feacabd,0x05474af0);
    __typeof__(&sceMp4CloseFile) closed=module_get_func_export(0x8feacabd,0x920623c8);
    assert(opened==sceMp4OpenFile && closed==sceMp4CloseFile && !SceMp4_finish());
    assert(!opened(NULL,(void *)1,(void *)2,3,4,5,6));
    assert(!opened((void *)1,NULL,NULL,0,0,0,0));
    assert(!opened("owned",(void *)1,NULL,0,0,0,0));
    char long_path[1024];memset(long_path,'x',sizeof(long_path));assert(!opened(long_path,NULL,NULL,0,0,0,0));
    assert(!default_opens);
    Source source={0};SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator a=allocator_for(&source);
    SceAvPlayerFileReplacement bad=io;bad.readOffset=(void *)1;
    assert(!opened("owned",&bad,&a,0,0,0,0) && !source.opens);
    bad.readOffset=(SceAvPlayerReadOffsetFile)(uintptr_t)&source;
    assert(!opened("owned",&bad,&a,0,0,0,0) && !source.opens);
    assert(!opened("owned",&io,(void *)1,0,0,0,0));
    source.bad_allocation=true;assert(!opened("owned",&io,&a,0,0,0,0) && !source.opens && !SceMp4_finish());
    source.bad_allocation=false;source.readonly_allocation=true;
    assert(!opened("owned",&io,&a,0,0,0,0) && !source.opens && !SceMp4_finish());
    source.readonly_allocation=false;source.failed_open=true;
    assert(!opened("owned",&io,&a,0,0,0,0) && !source.closes && source.allocations==source.frees);
    source.failed_open=false;source.mutate=true;source.original=&io;source.reenter=true;
    source.handle=opened("owned",&io,&a,0x11111111,2,3,4);assert(source.handle && SceMp4_finish()<0);
    assert(file_for(source.handle)->configuration[0]==0x11111111);
    source.close_on_read=source.close_on_allocate=true;
    Mp4File *owner=file_for(source.handle);
    assert(!source.reads && !mp4_session_movie(owner->session));
    uint32_t count=0xa5a5a5a5;uint64_t duration=0xa5a5a5a5a5a5a5a5;
    __typeof__(&sceMp4StartFileStreaming) start=module_get_func_export(0x8feacabd,0x30e49e4d);
    assert(start==sceMp4StartFileStreaming);
    assert(start(source.handle,(void *)1,&duration)<0 && duration==UINT64_C(0xa5a5a5a5a5a5a5a5) && !source.reads);
    assert(start(source.handle,&count,(void *)fixture)<0 && count==0xa5a5a5a5 && !source.reads);
    assert(!start(source.handle,&count,&duration) && count==1 && duration==200 && source.reads && source.busy_closes);
    unsigned reads=source.reads;
    assert(!start(source.handle,&count,&duration) && source.reads==reads);
    Mp4Packet *packet=NULL;assert(mp4_session_read(owner->session,0,&packet)==MP4_SESSION_OK);
    assert(!start(source.handle,&count,&duration) && count==1 && duration==200);
    assert(file_for(source.handle)==owner && source.busy_closes>=2 && !source.closes);
    source.close_on_read=source.close_on_allocate=false;
    source.failed_close=true;assert(closed(source.handle)<0 && SceMp4_finish()<0);
    Mp4PacketView v;assert(mp4_packet_view(packet,&v) && v.sample.size==3 && !memcmp(v.data,"ONE",3));
    assert(closed(source.handle)<0);mp4_packet_release(&packet);
    assert(!SceMp4_finish() && source.allocations==source.frees);
    release_record_tests(source.handle);
    assert(!SceMp4_finish());
    default_failed=true;assert(!opened("owned",NULL,NULL,0,0,0,0));default_failed=false;
    unsigned before=default_closes;default_bad=true;
    uint32_t bad_movie=opened("owned",NULL,NULL,0,0,0,0);assert(bad_movie);
    count=0xa5a5a5a5;duration=0;
    assert(start(bad_movie,&count,&duration)<0 && count==0xa5a5a5a5 && duration==UINT64_MAX && default_closes==before);
    assert(!closed(bad_movie) && default_closes==before+1);default_bad=false;
    assert(start(bad_movie,&count,&duration)<0 && count==0xa5a5a5a5);
    uint32_t first=opened("owned",NULL,NULL,0,0,0,0);assert(first && !closed(first));
    uint32_t next=opened("owned",NULL,NULL,0,0,0,0);assert(next && next!=first && closed(first)<0 && !closed(next));
    uint32_t held[MP4_FILES];
    for(unsigned i=0;i<MP4_FILES;++i){held[i]=opened("owned",NULL,NULL,0,0,0,0);assert(held[i]);}
    assert(!opened("owned",NULL,NULL,0,0,0,0));
    for(unsigned i=0;i<MP4_FILES;++i)assert(!closed(held[i]));
    start_race_test();start_duration_tests();
    Source concurrent={0};pthread_t threads[4];
    for(unsigned i=0;i<4;++i)assert(!pthread_create(&threads[i],NULL,parallel,&concurrent));
    for(unsigned i=0;i<4;++i)assert(!pthread_join(threads[i],NULL));
    assert(concurrent.opens==concurrent.closes && concurrent.allocations==concurrent.frees && !SceMp4_finish());
    next_handle=INT32_MAX;assert(!opened("owned",NULL,NULL,0,0,0,0) && !SceMp4_finish());
    assert(default_opens==default_closes);puts("MP4 guest Open/Close and teardown guard: PASS");return 0;
}
