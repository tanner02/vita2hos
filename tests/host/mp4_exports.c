#define _GNU_SOURCE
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
#include "mp4_codec_fixture.h"
#ifndef MAP_32BIT
#define MAP_32BIT 0
#endif
#include "mp4_provider_time_vectors.h"
static unsigned default_opens,default_closes;static bool default_bad,default_failed;
static bool descriptors[1024];
static bool host_media_probe;
static unsigned trace_records;
static char trace_lines[128][512];
bool media_probe_active(void){return host_media_probe;}
void media_probe_focus_current_thread(void){}
void media_probe_record(const char *format,...)
{
    if(!host_media_probe)return;
    assert(trace_records<128);va_list args;va_start(args,format);
    int n=vsnprintf(trace_lines[trace_records++],512,format,args);va_end(args);assert(n>0 && n<512);
}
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
    bool bad_allocation,fail_allocation,readonly_allocation,failed_open,failed_close,reenter,mutate,close_on_read,close_on_allocate;
    unsigned busy_closes;
    unsigned fail_read,reader_action;
    unsigned fail_allocate_at;
    uint64_t payload_start,advertised_size,read_end_limit;unsigned payload_reads;
    const unsigned char *data;size_t data_size;bool low_allocations,misaligned_allocation;pthread_barrier_t *gate;atomic_bool blocked;
    uint32_t handle;SceAvPlayerFileReplacement *original;
} Source;
static int source_open(void *object,const char *path)
{
    Source *s=object;assert(!strcmp(path,"owned") || !strcmp(path,"http://owned"));atomic_fetch_add(&s->opens,1);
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
    Source *s=object;unsigned read=atomic_fetch_add(&s->reads,1)+1;
    if(s->reader_action==1) {s->reader_action=0;sceMp4_D2871F1C(s->handle);}
    if(s->reader_action==2) {s->reader_action=0;assert(!sceMp4_C05DFF01(s->handle));}
    if(s->payload_start && offset>=s->payload_start)++s->payload_reads;
    if(read==s->fail_read)return -1;
    if(s->read_end_limit && (offset>s->read_end_limit || size>s->read_end_limit-offset))return -1;
    if(s->gate && !atomic_exchange(&s->blocked,true)) {
        (void)pthread_barrier_wait(s->gate);(void)pthread_barrier_wait(s->gate);
    }
    if(s->close_on_read){assert(sceMp4CloseFile(s->handle)<0 && SceMp4_finish()<0);++s->busy_closes;}
    size_t extent=s->data_size?s->data_size:sizeof(fixture);
    assert(offset<=extent && size<=extent-offset);
    unsigned n=size>5?5:size;memcpy(data,(s->data?s->data:fixture)+(size_t)offset,n);return (int)n;
}
static uint64_t source_size(void *object){Source *s=object;return s->advertised_size?s->advertised_size:s->data_size?s->data_size:sizeof(fixture);}
static void *source_allocate(void *object,uint32_t alignment,uint32_t size)
{
    Source *s=object;assert(alignment && !(alignment&(alignment-1)) && alignment<=(s->low_allocations?16:_Alignof(max_align_t)));
    if(s->close_on_allocate){assert(sceMp4CloseFile(s->handle)<0 && SceMp4_finish()<0);++s->busy_closes;}
    if(s->fail_allocation)return NULL;
    if(s->fail_allocate_at && atomic_load(&s->allocations)+1==s->fail_allocate_at)return NULL;
    if(s->bad_allocation)return (void *)1;
    if(s->readonly_allocation)return (void *)fixture;
    void *p;
    if(s->low_allocations) {
        void *mapping=mmap(NULL,(size_t)size+16,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT,-1,0);
        if(mapping==MAP_FAILED)return NULL;
        assert((uintptr_t)mapping+size+16<=UINT32_MAX);*(size_t *)mapping=(size_t)size+16;p=(char *)mapping+16+(s->misaligned_allocation?1:0);
    } else p=malloc(size);
    if(p)atomic_fetch_add(&s->allocations,1);
    return p;
}
static void source_free(void *object,void *data)
{
    Source *s=object;atomic_fetch_add(&s->frees,1);
    if(s->low_allocations) {void *mapping=(void *)(((uintptr_t)data&~(uintptr_t)15)-16);size_t size=*(size_t *)mapping;assert(!munmap(mapping,size));}
    else free(data);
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
static void unit_tests(void)
{
    /* Frozen packet-time observations from the owned provider runs, including
     * high media ticks and the float result that differs from exact floor. */
    void *aligned=native_allocate(NULL,64,65);assert(aligned && !((uintptr_t)aligned%64));native_deallocate(NULL,aligned);
    int64_t ticks;
    assert(packet_ticks(166666666,1000000000,&ticks) && ticks==15000);
    assert(packet_ticks(INT64_C(5833333333),1000000000,&ticks) && ticks==525000);
    assert(packet_ticks(1024,44100,&ticks) && ticks==2089);
    assert(packet_ticks(-1,12288,&ticks) && ticks==-7);
    assert(!packet_ticks(INT64_MAX,1,&ticks) && !packet_ticks(1,0,&ticks));
    Source s={.data=codec_audio,.data_size=sizeof(codec_audio),.low_allocations=true};
    SceAvPlayerFileReplacement io=io_for(&s);Mp4Allocator a=allocator_for(&s);
    uint32_t h=sceMp4OpenFile("owned",&io,&a,0,0,0,0),count=0;uint64_t duration=0;
    assert(h && !sceMp4Reset(h) && !sceMp4StartFileStreaming(h,&count,&duration) && count==1 && duration==200);
    __typeof__(&sceMp4EnableStream) enable=module_get_func_export(0x8feacabd,0x609e57ad);
    __typeof__(&sceMp4Reset) reset=module_get_func_export(0x8feacabd,0x40351e1a);
    __typeof__(&sceMp4GetNextUnit) next=module_get_func_export(0x8feacabd,0x20a01112);
    __typeof__(&sceMp4GetNextUnitData) copy=module_get_func_export(0x8feacabd,0xd092a066);
    assert(enable==sceMp4EnableStream && reset==sceMp4Reset && next==sceMp4GetNextUnit && copy==sceMp4GetNextUnitData);
    unsigned char unit[52]={0},old[52],data[8]={0};memset(unit+12,0xa5,40);memcpy(old,unit,52);
    assert(next(h,NULL)<0 && next(h,(void *)1)<0 && next(h,(void *)fixture)<0);
    long page_size=sysconf(_SC_PAGESIZE);assert(page_size>0);size_t page=(size_t)page_size;
    unsigned char *pages=NULL;assert(!posix_memalign((void **)&pages,page,page*2));memset(pages,0xa5,page*2);
    assert(!mprotect(pages+page,page,PROT_NONE));unsigned reads=s.reads;
    assert(next(h,pages+page-48)<0 && s.reads==reads);
    for(unsigned i=0;i<48;++i)assert(pages[page-48+i]==0xa5);
    assert(next(h,unit)==1 && !memcmp(old,unit,52) && copy(h,data)<0);
    assert(enable(h,-1,1)<0 && enable(h,1,1)<0);
    assert(!enable(h,0,0x100) && next(h,unit)==1);
    assert(!enable(h,0,0x101));s.handle=h;s.close_on_read=s.close_on_allocate=true;
    assert(!next(h,unit) && s.busy_closes && !s.closes);
    s.close_on_read=s.close_on_allocate=false;
    assert(unit_word(unit,8)==3 && unit_word(unit,0x28)==1 && !unit_word(unit,0x2c) && !unit[0x30]);
    assert(unit_word(unit,12)==0xa5a5a5a5 && unit[49]==0xa5 && unit[50]==0xa5 && unit[51]==0xa5);
    assert(!copy(h,data) && !memcmp(data,"ONE",3));uint32_t buffer=unit_word(unit,0);
    assert(copy(h,(void *)fixture)<0);
    assert(!enable(h,0,0) && !reset(h) && next(h,unit)==1 && !enable(h,0,1));
    assert(!next(h,unit) && unit_word(unit,0)==buffer && unit_word(unit,8)==5 && !copy(h,data) && !memcmp(data,"BYTES",5));
    assert(copy(h,pages+page-4)<0);
    for(unsigned i=0;i<4;++i)assert(pages[page-4+i]==0xa5);
    assert(!mprotect(pages+page,page,PROT_READ|PROT_WRITE));free(pages);
    memcpy(old,unit,52);assert(next(h,unit)==1 && !memcmp(old,unit,52));
    sceMp4ReleaseBuffer(h,unit);assert(copy(h,data)<0);
    assert(!reset(h));unit_store(unit,0,1);unit_store(unit,4,UINT32_MAX);memcpy(old,unit,52);
    assert(next(h,unit)<0 && !memcmp(old,unit,52));
    Mp4PacketView pending;assert(mp4_packet_view(file_for(h)->pending[0],&pending));
    unit_store(unit,0,(uint32_t)(uintptr_t)pending.data);unit_store(unit,4,3);memcpy(old,unit,52);
    assert(next(h,unit)<0 && !memcmp(old,unit,52) && !memcmp(pending.data,"ONE",3));
    memset(unit,0,12);Mp4File *owner=file_for(h);uint32_t budget=owner->buffer_bytes;owner->buffer_bytes=MP4_UNIT_BYTES;
    assert(next(h,unit)<0 && !unit_word(unit,0));owner->buffer_bytes=budget;
    s.fail_allocation=true;assert(next(h,unit)<0 && !unit_word(unit,0));s.fail_allocation=false;
    s.misaligned_allocation=true;assert(next(h,unit)<0 && !unit_word(unit,0));s.misaligned_allocation=false;
    assert(!next(h,unit) && unit_word(unit,8)==3 && !copy(h,data) && !memcmp(data,"ONE",3));
    for(unsigned i=0;i<100;++i) {
        assert(!reset(h));sceMp4ReleaseBuffer(h,unit);
        assert(!next(h,unit) && !copy(h,data) && !memcmp(data,"ONE",3));
    }
    assert(!sceMp4CloseFile(h) && s.closes==1 && s.allocations==s.frees && !SceMp4_finish());
    sceMp4ReleaseBuffer(h,unit);assert(!unit_word(unit,0) && copy(h,data)<0);
    (void)codec_avc;(void)codec_audio_nodsi;(void)config_avc;(void)config_audio;(void)config_audio_nodsi;
}
static void reference_tests(void)
{
    __typeof__(&sceMp4GetNextUnit2Ref) ref2=module_get_func_export(0x8feacabd,0x32a15788);
    __typeof__(&sceMp4GetNextUnit3Ref) ref3=module_get_func_export(0x8feacabd,0x40c64dc0);
    assert(ref2==sceMp4GetNextUnit2Ref && ref3==sceMp4GetNextUnit3Ref);
    Source source={.data=codec_avc_refs,.data_size=sizeof(codec_avc_refs),.low_allocations=true};
    SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator allocator=allocator_for(&source);
    uint32_t h=sceMp4OpenFile("owned",&io,&allocator,0,0,0,0),count=0,index;uint64_t duration=0;assert(h);source.handle=h;
    unsigned char unit[56]={0},trial[56],old[56];memset(unit+12,0xa5,44);
    memcpy(old,unit,56);assert(ref2(h,unit)<0 && ref3(h,unit)<0 && !memcmp(old,unit,56));
    assert(!sceMp4StartFileStreaming(h,&count,&duration) && count==1);
    sceMp4_D2871F1C(h); /* Exercise every source-read failure through the public bypass control. */
    assert(ref2(h,unit)<0 && ref3(h,unit)<0 && !memcmp(old,unit,56));
    assert(!sceMp4EnableStream(h,0,1));Mp4File *f=file_for(h);
    unsigned reads=source.reads;assert(ref2(h,NULL)<0 && ref3(h,(void *)fixture)<0 && source.reads==reads);
    source.close_on_read=source.close_on_allocate=true;source.reads=0;
    assert(!ref2(h,unit) && source.busy_closes);unsigned calls=source.reads;
    source.close_on_read=source.close_on_allocate=false;
    assert(logical_index(f,0,&index) && index==1 && unit_word(unit,8)==19 && unit_word(unit,40)==1 && unit[48]==1);
    assert(!memcmp((void *)(uintptr_t)unit_word(unit,0),"\0\0\1\x67",4));
    uint32_t budget=f->buffer_bytes;assert(f->last_unit==unit);
    for(unsigned n=1;n<=calls;++n) {
        assert(!sceMp4Reset(h));Mp4Sample sample,again;assert(mp4_session_peek(f->session,0,&sample)==MP4_SESSION_OK);
        memset(trial,0xa5,56);memset(trial,0,12);memcpy(old,trial,56);
        source.reads=0;source.fail_read=n;
        assert(ref2(h,trial)<0 && !memcmp(trial,old,56));source.fail_read=0;
        assert(logical_index(f,0,&index) && !index && !f->pending[0] && f->last_unit==unit && f->buffer_bytes==budget);
        reads=source.reads;assert(mp4_session_peek(f->session,0,&again)==MP4_SESSION_OK && again.offset==sample.offset && source.reads==reads);
    }
    source.fail_allocate_at=source.allocations+2;
    memset(trial,0,12);memcpy(old,trial,56);assert(ref2(h,trial)<0 && !memcmp(trial,old,56));source.fail_allocate_at=0;
    assert(logical_index(f,0,&index) && !index && f->buffer_bytes==budget);
    unit_store(trial,0,1);unit_store(trial,4,UINT32_MAX);memcpy(old,trial,56);
    assert(ref2(h,trial)<0 && !memcmp(trial,old,56) && logical_index(f,0,&index) && !index);
    assert(sceMp4GetNextUnit(h,trial)<0 && !memcmp(trial,old,56) && f->pending[0] && logical_index(f,0,&index) && !index);
    Mp4Packet *pending=f->pending[0];memset(trial,0,12);memcpy(old,trial,56);source.fail_allocation=true;
    assert(ref2(h,trial)<0 && !memcmp(trial,old,56) && f->pending[0]==pending && logical_index(f,0,&index) && !index);
    source.fail_allocation=false;
    assert(!ref2(h,trial) && !f->pending[0] && logical_index(f,0,&index) && index==1 && unit_word(trial,8)==19);
    assert(!sceMp4GetNextUnit(h,trial) && unit_word(trial,8)==6 && logical_index(f,0,&index) && index==2);
    assert(!ref3(h,trial) && unit_word(trial,8)==19 && logical_index(f,0,&index) && !index);
    assert(!sceMp4GetNextUnit(h,trial) && unit_word(trial,8)==19 && logical_index(f,0,&index) && index==1);
    assert(trial[52]==0xa5 && trial[55]==0xa5 && !sceMp4CloseFile(h) && source.allocations==source.frees && !SceMp4_finish());
}
static void reference_two_track_tests(void)
{
    Source source={.data=codec_avc_refs_two,.data_size=sizeof(codec_avc_refs_two),.low_allocations=true};
    SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator allocator=allocator_for(&source);
    uint32_t h=sceMp4OpenFile("owned",&io,&allocator,0,0,0,0),count=0,index;uint64_t duration=0;
    assert(h && !sceMp4StartFileStreaming(h,&count,&duration) && count==2 && !sceMp4EnableStream(h,0,1) && !sceMp4EnableStream(h,1,1));
    sceMp4_D2871F1C(h);
    Mp4File *f=file_for(h);unsigned char unit[56]={0},trial[56],old[56];memset(unit+12,0xa5,44);
    source.reads=0;assert(!sceMp4GetNextUnit2Ref(h,unit));unsigned calls=source.reads;
    assert(unit_word(unit,44)==1 && logical_index(f,0,&index) && !index && logical_index(f,1,&index) && index==1);
    uint32_t budget=f->buffer_bytes;
    for(unsigned n=1;n<=calls;++n) {
        assert(!sceMp4Reset(h));Mp4Sample a,b,again;
        assert(mp4_session_peek(f->session,0,&a)==MP4_SESSION_OK && mp4_session_peek(f->session,1,&b)==MP4_SESSION_OK);
        memset(trial,0xa5,56);memset(trial,0,12);memcpy(old,trial,56);source.reads=0;source.fail_read=n;
        assert(sceMp4GetNextUnit2Ref(h,trial)<0 && !memcmp(trial,old,56));source.fail_read=0;
        assert(logical_index(f,0,&index) && !index && logical_index(f,1,&index) && !index && f->buffer_bytes==budget && f->last_unit==unit);
        unsigned reads=source.reads;
        assert(mp4_session_peek(f->session,0,&again)==MP4_SESSION_OK && again.offset==a.offset);
        assert(mp4_session_peek(f->session,1,&again)==MP4_SESSION_OK && again.offset==b.offset && source.reads==reads);
    }
    assert(!sceMp4GetNextUnit2Ref(h,trial) && unit_word(trial,44)==1);
    assert(!sceMp4CloseFile(h) && source.allocations==source.frees && !SceMp4_finish());
}
#if defined(__arm__)
__attribute__((naked,noinline)) static int jump_words(uint32_t handle,uint32_t ignored,uint32_t low,uint32_t high)
{
    __asm__ volatile("b sceMp4JumpPTS");
}
#endif
static void jump_tests(void)
{
    __typeof__(&sceMp4JumpPTS) jump=module_get_func_export(0x8feacabd,0x96676ba0);assert(jump==sceMp4JumpPTS && jump(0,0)==-1);
    Source source={.data=codec_avc_refs_two,.data_size=sizeof(codec_avc_refs_two),.low_allocations=true,.payload_start=CODEC_AVC_REFS_TWO_PAYLOAD};
    SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator allocator=allocator_for(&source);
    uint32_t h=sceMp4OpenFile("owned",&io,&allocator,0,0,0,0),count=0,index;uint64_t duration=0;assert(h && jump(h,0)==-1);source.handle=h;
    assert(!sceMp4StartFileStreaming(h,&count,&duration) && jump(h,0)==-3 && !sceMp4EnableStream(h,0,1) && !sceMp4EnableStream(h,1,1));
    sceMp4_D2871F1C(h);
    source.payload_reads=0; /* Start may prefetch bytes beyond the metadata. */
    Mp4File *f=file_for(h);source.close_on_read=true;
    assert(!jump(h,900) && source.busy_closes && !source.payload_reads && logical_index(f,0,&index) && !index && logical_index(f,1,&index) && index==1);
    source.close_on_read=false;
    unsigned char unit[52]={0},old[52],copy[32];assert(!sceMp4GetNextUnit(h,unit) && unit_word(unit,8)==19);memcpy(old,unit,52);
    unsigned payloads=source.payload_reads;uint32_t budget=f->buffer_bytes;
    assert(!sceMp4Reset(h));source.reads=0;assert(!jump(h,900));unsigned calls=source.reads;
    for(unsigned n=1;n<=calls;++n) {
        assert(!sceMp4Reset(h));Mp4Sample a,b,again;assert(mp4_session_peek(f->session,0,&a)==MP4_SESSION_OK && mp4_session_peek(f->session,1,&b)==MP4_SESSION_OK);
        bool boot0=f->bootstrap[0],boot1=f->bootstrap[1];source.reads=0;source.fail_read=n;
        assert(jump(h,900)==-1);source.fail_read=0;
        assert(logical_index(f,0,&index) && !index && logical_index(f,1,&index) && !index && f->bootstrap[0]==boot0 && f->bootstrap[1]==boot1);
        assert(f->buffer_bytes==budget && f->last_unit==unit && !memcmp(unit,old,52) && source.payload_reads==payloads);
        unsigned reads=source.reads;
        assert(mp4_session_peek(f->session,0,&again)==MP4_SESSION_OK && again.offset==a.offset && mp4_session_peek(f->session,1,&again)==MP4_SESSION_OK && again.offset==b.offset && source.reads==reads);
    }
    assert(jump(h,UINT64_MAX)==-2 && logical_index(f,0,&index) && !index && !memcmp(unit,old,52));
    unsigned char invalid[52]={0};unit_store(invalid,0,1);unit_store(invalid,4,UINT32_MAX);
    assert(sceMp4GetNextUnit(h,invalid)<0 && f->pending[0]);Mp4Packet *pending=f->pending[0];
    assert(jump(h,UINT64_MAX)==-2 && f->pending[0]==pending && logical_index(f,0,&index) && !index);
    payloads=source.payload_reads;assert(!jump(h,900) && !f->pending[0] && source.payload_reads==payloads);
    assert(!sceMp4GetNextUnitData(h,copy) && !memcmp(copy,(void *)(uintptr_t)unit_word(unit,0),unit_word(unit,8)));
    assert(!sceMp4EnableStream(h,1,0) && !sceMp4Reset(h));
    while(!sceMp4GetNextUnit(h,unit)) {}assert(logical_index(f,0,&index) && index==2);
    source.fail_read=source.reads+1;assert(jump(h,900)==-1 && logical_index(f,0,&index) && index==2);source.fail_read=0;
    assert(jump(h,UINT64_MAX)==-2 && logical_index(f,0,&index) && !index);
    assert(!jump(h,0) && logical_index(f,0,&index) && !index && logical_index(f,1,&index) && !index);
#if defined(__arm__)
    assert(!jump_words(h,0xa5a5a5a5,0,0) && jump_words(h,0,0,1)==-2);
#endif
    assert(!sceMp4CloseFile(h) && source.allocations==source.frees && !SceMp4_finish());
    Source audio={.data=codec_audio,.data_size=sizeof(codec_audio),.low_allocations=true};io=io_for(&audio);allocator=allocator_for(&audio);
    h=sceMp4OpenFile("owned",&io,&allocator,0,0,0,0);assert(h && !sceMp4StartFileStreaming(h,&count,&duration) && !sceMp4EnableStream(h,0,1));
    assert(!jump(h,0) && logical_index(file_for(h),0,&index) && index==1);
    memset(unit,0,52);assert(!sceMp4GetNextUnit(h,unit) && unit_word(unit,8)==5 && !memcmp((void *)(uintptr_t)unit_word(unit,0),"BYTES",5));
    assert(jump(h,0)==-3 && !sceMp4Reset(h) && jump(h,900)==-2 && logical_index(file_for(h),0,&index) && !index);
    assert(!sceMp4CloseFile(h) && audio.allocations==audio.frees && !SceMp4_finish());
}
static void metadata_tests(void)
{
    __typeof__(&sceMp4_D5B26179) compact=module_get_func_export(0x8feacabd,0xd5b26179);
    __typeof__(&sceMp4GetStreamInfo) named=module_get_func_export(0x8feacabd,0x8be0e3d3);
    assert(compact==sceMp4_D5B26179 && named==sceMp4GetStreamInfo);
    for(unsigned variant=0;variant<3;++variant) {
        unsigned char bytes[sizeof(codec_audio)];memcpy(bytes,codec_audio,sizeof(bytes));
        unsigned char *entry=memmem(bytes,sizeof(bytes),"mp4a",4),*asc=memmem(bytes,sizeof(bytes),config_audio,sizeof(config_audio));assert(entry && asc);
        if(variant) {asc[0]=0x13;asc[1]=0x08;}
        if(variant==2) {memset(entry+4+16,0,4);memset(entry+4+24,0,4);}
        unsigned char *mdhd=memmem(bytes,sizeof(bytes),"mdhd",4);assert(mdhd);
        uint16_t language=variant==1?0x15c7:variant==2?0x2a0e:0;
        mdhd[24]=(unsigned char)(language>>8);mdhd[25]=(unsigned char)language;
        const char *language_text=variant==1?"eng":variant==2?"jpn":"```";
        Source source={.data=bytes,.data_size=sizeof(bytes),.low_allocations=true};SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator a=allocator_for(&source);
        uint32_t h=sceMp4OpenFile("owned",&io,&a,0,0,0,0),count=0;uint64_t duration=0;assert(h);source.handle=h;
        unsigned char c[320],n[344],old[344];memset(c,0xa5,sizeof(c));memcpy(old,c,sizeof(c));
        assert(compact(h,0,c)<0 && !memcmp(c,old,sizeof(c)));
        assert(!sceMp4StartFileStreaming(h,&count,&duration));unsigned reads=source.reads;
        assert(compact(h,-1,c)<0 && compact(h,1,c)<0 && compact(h,0,(void *)fixture)<0 && named(h,0,NULL)<0 && source.reads==reads);
        long page_size=sysconf(_SC_PAGESIZE);assert(page_size>0);size_t page=(size_t)page_size;
        unsigned char *pages=NULL;assert(!posix_memalign((void **)&pages,page,page*2));memset(pages,0xa5,page*2);
        assert(!mprotect(pages+page,page,PROT_NONE));
        assert(compact(h,0,pages+page-319)<0 && named(h,0,pages+page-343)<0 && source.reads==reads);
        for(unsigned i=0;i<343;++i)assert(pages[page-343+i]==0xa5);
        assert(!mprotect(pages+page,page,PROT_READ|PROT_WRITE));free(pages);
        source.close_on_read=source.close_on_allocate=true;
        assert(!compact(h,0,c) && source.busy_closes);source.close_on_read=source.close_on_allocate=false;
        uint32_t rate=variant==2?24000:44100,channels=variant==2?1:2;
        assert(unit_word(c,0)==1 && unit_word(c,4)==2 && unit_word(c,8)==rate && unit_word(c,12)==16 && unit_word(c,28)==channels);
        assert(unit_word(c,16)==128000 && unit_word(c,20)==96000 && !unit_word(c,24));
        for(unsigned i=32;i<56;++i)assert(c[i]==0xa5);
        assert(!memcmp(c+56,language_text,3) && !c[59] && c[60]==2 && !c[61] && !memcmp(c+62,asc,2));
        for(unsigned i=64;i<sizeof(c);++i)assert(c[i]==0xa5);
        memset(n,0xa5,sizeof(n));assert(!named(h,0,n));
        assert(unit_word(n,0)==1 && unit_word(n,4)==2 && unit_word(n,56)==rate && unit_word(n,60)==16 && unit_word(n,76)==channels);
        assert(unit_word(n,64)==128000 && unit_word(n,68)==96000 && !unit_word(n,72));
        for(unsigned i=8;i<56;++i)assert(n[i]==0xa5);
        assert(!memcmp(n+80,language_text,3) && !n[83] && n[84]==2 && !memcmp(n+85,asc,2));
        for(unsigned i=87;i<sizeof(n);++i)assert(n[i]==0xa5);
        unsigned char unit[52]={0};assert(sceMp4GetNextUnit(h,unit)==1 && !sceMp4EnableStream(h,0,1) && !sceMp4GetNextUnit(h,unit));
        assert(unit_word(unit,8)==3 && !memcmp((void *)(uintptr_t)unit_word(unit,0),"ONE",3));
        assert(!sceMp4CloseFile(h) && source.allocations==source.frees && !SceMp4_finish());
    }
    /* A structurally valid avcC with a truncated SPS must not publish a
     * partly populated metadata record. Unit/container parsing stays separate. */
    Source source={.data=codec_avc,.data_size=sizeof(codec_avc)};SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator a=allocator_for(&source);
    uint32_t h=sceMp4OpenFile("owned",&io,&a,0,0,0,0),count=0;uint64_t duration=0;assert(h && !sceMp4StartFileStreaming(h,&count,&duration));
    unsigned char info[344],old[344];memset(info,0xa5,sizeof(info));memcpy(old,info,sizeof(info));
    assert(compact(h,0,info)<0 && !memcmp(info,old,sizeof(info)) && named(h,0,info)<0 && !memcmp(info,old,sizeof(info)));
    assert(!sceMp4CloseFile(h) && source.allocations==source.frees && !SceMp4_finish());
}
static int metadata_file(const char *path)
{
    FILE *file=fopen(path,"rb");assert(file && !fseeko(file,0,SEEK_END));off_t length=ftello(file);
    assert(length>0 && length<16*1024*1024 && !fseeko(file,0,SEEK_SET));unsigned char *bytes=malloc((size_t)length);
    assert(bytes && fread(bytes,1,(size_t)length,file)==(size_t)length && !fclose(file));
    Source source={.data=bytes,.data_size=(size_t)length,.low_allocations=true};SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator a=allocator_for(&source);
    uint32_t h=sceMp4OpenFile("owned",&io,&a,0,0,0,0),count=0;uint64_t duration=0;assert(h && !sceMp4StartFileStreaming(h,&count,&duration));
    printf("MOVIE %u %" PRIu64 "\n",count,duration);
    for(uint32_t i=0;i<count;++i) {
        unsigned char c[320],n[344];memset(c,0xa5,sizeof(c));memset(n,0xa5,sizeof(n));
        int compact=sceMp4_D5B26179(h,(int32_t)i,c),named=sceMp4GetStreamInfo(h,(int32_t)i,n);
        printf("META %u %d ",i,compact);for(unsigned j=0;j<sizeof(c);++j)printf("%02x",c[j]);
        printf(" %d ",named);for(unsigned j=0;j<sizeof(n);++j)printf("%02x",n[j]);putchar('\n');
    }
    assert(!sceMp4CloseFile(h) && !SceMp4_finish() && source.allocations==source.frees);free(bytes);puts("METADATA PASS");return 0;
}
static int references_file(const char *path,const char *mode,const char *sequence)
{
    FILE *file=fopen(path,"rb");assert(file && !fseeko(file,0,SEEK_END));off_t length=ftello(file);
    assert(length>0 && length<16*1024*1024 && !fseeko(file,0,SEEK_SET));unsigned char *bytes=malloc((size_t)length);
    assert(bytes && fread(bytes,1,(size_t)length,file)==(size_t)length && !fclose(file));
    Source source={.data=bytes,.data_size=(size_t)length,.low_allocations=true};SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator a=allocator_for(&source);
    uint32_t h=sceMp4OpenFile("owned",&io,&a,0,0,0,0),count=0;uint64_t duration=0;
    assert(h && !sceMp4StartFileStreaming(h,&count,&duration));
    for(uint32_t i=0;i<count;++i) {
        unsigned char info[320]={0};assert(!sceMp4_D5B26179(h,(int32_t)i,info));uint32_t type=unit_word(info,0);
        if(!strcmp(mode,"all") || (!strcmp(mode,"video-only") && !type) || (!strcmp(mode,"audio-only") && type==1))assert(!sceMp4EnableStream(h,(int32_t)i,1));
    }
    unsigned char unit[56];memset(unit,0xa5,sizeof(unit));memset(unit,0,12);
    char *commands=strdup(sequence);assert(commands);
    for(char *name=strtok(commands,",");name;name=strtok(NULL,",")) {
        int result;unsigned k=0;
        if(!strcmp(name,"drain")) {for(;k<1000;++k) {result=sceMp4GetNextUnit(h,unit);if(result)break;}assert(k<1000);}
        else if(name[0]=='j')result=sceMp4JumpPTS(h,strtoull(name+1,NULL,10));
        else if(!strcmp(name,"ref2"))result=sceMp4GetNextUnit2Ref(h,unit);
        else if(!strcmp(name,"ref3"))result=sceMp4GetNextUnit3Ref(h,unit);
        else {assert(!strcmp(name,"next"));result=sceMp4GetNextUnit(h,unit);}
        printf("REF %s %d %u %u",name,result,k,count);
        for(uint32_t i=0;i<count;++i) {uint32_t index;assert(logical_index(file_for(h),i,&index));printf(" %u",index);}
        printf(" RECORD ");for(unsigned i=0;i<sizeof(unit);++i)printf("%02x",unit[i]);
        printf(" DATA ");
        if(!result && strcmp(name,"drain") && name[0]!='j') {
            uint32_t size=unit_word(unit,8);const unsigned char *data=(void *)(uintptr_t)unit_word(unit,0);
            unsigned char *copy=malloc(size?size:1);assert(copy && !sceMp4GetNextUnitData(h,copy) && !memcmp(copy,data,size));free(copy);
            for(uint32_t i=0;i<size;++i)printf("%02x",data[i]);
        } else putchar('-');
        putchar('\n');
    }
    free(commands);assert(!sceMp4CloseFile(h) && !SceMp4_finish() && source.allocations==source.frees);free(bytes);puts("REFERENCES PASS");return 0;
}
static int stream_file(const char *path,bool native)
{
    FILE *file=fopen(path,"rb");assert(file && !fseeko(file,0,SEEK_END));off_t length=ftello(file);
    assert(length>0 && length<16*1024*1024 && !fseeko(file,0,SEEK_SET));
    unsigned char *bytes=malloc((size_t)length);assert(bytes && fread(bytes,1,(size_t)length,file)==(size_t)length && !fclose(file));
    Source s={.data=bytes,.data_size=(size_t)length,.low_allocations=!native};SceAvPlayerFileReplacement io=io_for(&s);Mp4Allocator a=allocator_for(&s);
    uint32_t h=sceMp4OpenFile("owned",&io,native?NULL:&a,0,0,0,0),count=0;uint64_t duration=0;assert(h);
    assert(!sceMp4StartFileStreaming(h,&count,&duration));printf("MOVIE %u %" PRIu64 "\n",count,duration);
    for(uint32_t i=0;i<count;++i)assert(!sceMp4EnableStream(h,(int32_t)i,1));
    unsigned char unit[52]={0},first_record[52];unsigned char *first_data=NULL;unsigned packets=0;
    for(;;) {
        int result=sceMp4GetNextUnit(h,unit);if(result==1)break;assert(!result && packets++<65536);
        int64_t pts;uint64_t dts,ticks;memcpy(&pts,unit+16,8);memcpy(&dts,unit+24,8);memcpy(&ticks,unit+32,8);
        uint32_t size=unit_word(unit,8);const unsigned char *data=(void *)(uintptr_t)unit_word(unit,0);
        assert(!((uintptr_t)data%16));
        unsigned char *copy=malloc(size?size:1);assert(copy && !sceMp4GetNextUnitData(h,copy) && !memcmp(copy,data,size));free(copy);
        if(!first_data) {memcpy(first_record,unit,52);first_data=malloc(size?size:1);assert(first_data);memcpy(first_data,data,size);}
        printf("UNIT %u %u %" PRId64 " %" PRIu64 " %" PRIu64 " %u %u ",unit_word(unit,44),size,pts,dts,ticks,unit_word(unit,40),unit[48]);
        for(uint32_t i=0;i<size;++i)printf("%02x",data[i]);
        putchar('\n');
    }
    assert(first_data && !sceMp4Reset(h) && !sceMp4GetNextUnit(h,unit));
    assert(!memcmp(unit+8,first_record+8,44) && !memcmp((void *)(uintptr_t)unit_word(unit,0),first_data,unit_word(unit,8)));
    free(first_data);assert(!sceMp4CloseFile(h) && !SceMp4_finish() && s.allocations==s.frees);free(bytes);puts("STREAM PASS");return 0;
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
static void *stopped_next(void *object)
{
    Source *s=object;unsigned char unit[52]={0},old[52];memcpy(old,unit,52);
    assert(sceMp4GetNextUnit(s->handle,unit)<0 && !memcmp(unit,old,52));return NULL;
}
static void enabled_stream_tests(void)
{
    unsigned char bytes[sizeof(codec_avc_refs_two)],unit[52];unsigned headers[2],found=0;
    memcpy(bytes,codec_avc_refs_two,sizeof(bytes));
    for(unsigned i=4;i+8<sizeof(bytes);++i)if(!memcmp(bytes+i,"tkhd",4)) {assert(found<2);headers[found++]=i+4;}
    assert(found==2);const uint32_t first_flags[]={0,1,2,3,4,5,7,0xffffff};
    for(unsigned a=0;a<sizeof(first_flags)/sizeof(*first_flags);++a)for(unsigned b=0;b<4;++b) {
        uint32_t flags[]={first_flags[a],b};
        for(unsigned i=0;i<2;++i)for(unsigned j=0;j<3;++j)bytes[headers[i]+1+j]=(unsigned char)(flags[i]>>(16-j*8));
        Source source={.data=bytes,.data_size=sizeof(bytes),.low_allocations=true};
        SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator allocator=allocator_for(&source);
        uint32_t h=sceMp4OpenFile("owned",&io,&allocator,0,0,0,0),count=0xa5a5a5a5;uint64_t duration=0;assert(h);
        unsigned wanted=(flags[0]&1)+(flags[1]&1);int result=sceMp4StartFileStreaming(h,&count,&duration);
        if(!wanted)assert(result<0 && count==0xa5a5a5a5 && duration==UINT64_MAX);
        else {
            assert(!result && count==wanted && duration==200);Mp4File *f=file_for(h);const Mp4Movie *movie=mp4_session_movie(f->session);
            unsigned selected=0;for(unsigned i=0;i<2;++i)if(flags[i]&1)assert(movie->tracks[selected++].id==i+1);
            assert(sceMp4EnableStream(h,wanted,1)<0 && !sceMp4EnableStream(h,0,1));
            memset(unit,0,sizeof(unit));assert(!sceMp4GetNextUnit(h,unit) && unit_word(unit,44)==0 && unit_word(unit,8)==19);
            assert(!sceMp4JumpPTS(h,0) && !sceMp4GetNextUnit2Ref(h,unit) && unit_word(unit,44)==0);
        }
        assert(!sceMp4CloseFile(h) && source.allocations==source.frees && !SceMp4_finish());
    }
    memcpy(bytes,codec_avc_refs_two,sizeof(bytes));bytes[headers[0]+3]=0;
    /* Disabled invalid media does not prevent preparation of the next track. */
    for(unsigned i=4;i+5<sizeof(bytes);++i)if(!memcmp(bytes+i,"mdhd",4)) {bytes[i+4]=2;break;}
    Source source={.data=bytes,.data_size=sizeof(bytes),.low_allocations=true};
    SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator allocator=allocator_for(&source);
    uint32_t h=sceMp4OpenFile("owned",&io,&allocator,0,0,0,0),count=0;uint64_t duration=0;
    assert(h && !sceMp4StartFileStreaming(h,&count,&duration) && count==1 && mp4_session_movie(file_for(h)->session)->tracks[0].id==2);
    assert(!sceMp4CloseFile(h) && source.allocations==source.frees && !SceMp4_finish());
}
static void unit_call_trace_tests(void)
{
    host_media_probe=false;trace_records=0;
    assert(sceMp4GetNextUnit(0,(void *)1)<0);
    assert(!trace_records && !atomic_load(&unit_calls[0]));
    host_media_probe=true;
    for(unsigned i=0;i<20;++i) {
        assert(sceMp4GetNextUnit(0,(void *)1)<0);
        assert(sceMp4GetNextUnit2Ref(0,(void *)1)<0);
        assert(sceMp4GetNextUnit3Ref(0,(void *)1)<0);
    }
    unsigned counts[3]={0};assert(trace_records==12);
    for(unsigned i=0;i<trace_records;++i) {
        unsigned op=99;assert(sscanf(trace_lines[i],"MP4_UNIT_CALL op=%u",&op)==1 && op<3);
        assert(strstr(trace_lines[i],"handle=0x00000000") && strstr(trace_lines[i],"unit=0x1"));++counts[op];
    }
    for(unsigned i=0;i<3;++i) {
        assert(counts[i]==4 && atomic_load(&unit_calls[i])==4);
        atomic_store(&unit_calls[i],0); /* Isolate the next diagnostic test. */
    }
    host_media_probe=false;trace_records=0;
}
static void trace_budget_tests(void)
{
    host_media_probe=true;trace_records=0;
    Source source={.data=codec_audio,.data_size=sizeof(codec_audio),.low_allocations=true};
    SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator allocator=allocator_for(&source);
    uint32_t h=sceMp4OpenFile("owned",&io,&allocator,0,0,0,0),count=0;uint64_t duration=0;
    assert(h && !sceMp4StartFileStreaming(h,&count,&duration) && !sceMp4EnableStream(h,0,1));
    unsigned char unit[52]={0},copied[8];
    for(unsigned i=0;i<20;++i) {
        assert(!sceMp4Reset(h) && !sceMp4GetNextUnit(h,unit) && !sceMp4GetNextUnit(h,unit));
        assert(!sceMp4GetNextUnitData(h,copied) && !memcmp(copied,"BYTES",5));
        for(unsigned n=0;n<20;++n)assert(sceMp4GetNextUnit(h,unit)==1);
    }
    assert(!sceMp4Reset(h));source.fail_allocation=true;
    unsigned char before[52];memcpy(before,unit,52);
    for(unsigned n=0;n<20;++n)assert(sceMp4GetNextUnit(h,unit)<0 && !memcmp(unit,before,52));
    source.fail_allocation=false;assert(!sceMp4GetNextUnit(h,unit) && !sceMp4CloseFile(h));
    unsigned units=0,errors=0,ends=0;
    for(unsigned i=0;i<trace_records;++i)if(strstr(trace_lines[i],"MP4_UNIT_RESULT")) {
        ++units;errors+=strstr(trace_lines[i],"result=-1")!=NULL;ends+=strstr(trace_lines[i],"result=1")!=NULL;
    }
    printf("MP4 bounded trace: %u total, %u unit records, %u errors, %u EOF records\n",trace_records,units,errors,ends);
    assert(units<=6 && errors==1 && ends>=1 && ends<=4 && trace_records<32 && source.allocations==source.frees && !SceMp4_finish());
    host_media_probe=false;
}
static void stream_info_trace_tests(void)
{
    for(unsigned enabled=0;enabled<2;++enabled) {
        host_media_probe=enabled;trace_records=0;
        Source source={.data=codec_audio_32,.data_size=sizeof(codec_audio_32),.low_allocations=true};
        SceAvPlayerFileReplacement io=io_for(&source);Mp4Allocator allocator=allocator_for(&source);
        uint32_t h=sceMp4OpenFile("owned",&io,&allocator,0,0,0,0),count=0;uint64_t duration=0;
        assert(h && !sceMp4StartFileStreaming(h,&count,&duration) && count==32);
        unsigned char compact[320]={0},named[344]={0},saved[320];
        for(unsigned i=0;i<32;++i) {
            assert(!sceMp4_D5B26179(h,(int32_t)i,compact));
            assert(!sceMp4GetStreamInfo(h,(int32_t)i,named));
        }
        unsigned before=trace_records;
        for(unsigned n=0;n<20;++n) {
            assert(!sceMp4_D5B26179(h,31,compact) && !sceMp4GetStreamInfo(h,31,named));
        }
        assert(trace_records==before);
        memcpy(saved,compact,sizeof(saved));
        for(unsigned n=0;n<20;++n) {
            assert(sceMp4_D5B26179(h,n?INT32_MAX:32,compact)<0);
            assert(!memcmp(saved,compact,sizeof(saved)));
        }
        unsigned info=0,errors=0,stacks=0;bool highest[2]={false,false};
        for(unsigned i=0;i<trace_records;++i)if(strstr(trace_lines[i],"MP4_INFO_STACK_CANDIDATES"))++stacks;
        for(unsigned i=0;i<trace_records;++i)if(strstr(trace_lines[i],"MP4_INFO_RESULT")) {
            ++info;
            if(strstr(trace_lines[i],"result=-1")) {++errors;continue;}
            assert(strstr(trace_lines[i],"type=1 codec=2") && strstr(trace_lines[i],"config_bytes=2"));
            if(strstr(trace_lines[i],"index=31 named=0"))highest[0]=true;
            if(strstr(trace_lines[i],"index=31 named=1"))highest[1]=true;
        }
        assert(enabled?(info==65 && errors==1 && stacks==1 && highest[0] && highest[1]):!trace_records);
        assert(!file_for(h)->enabled && !sceMp4EnableStream(h,31,1));
        assert(!sceMp4CloseFile(h) && source.allocations==source.frees && !SceMp4_finish());
    }
    host_media_probe=false;
}
static void reader_control_tests(void)
{
    __typeof__(&sceMp4_CB91CEBC) resume=module_get_func_export(0x8feacabd,0xcb91cebc);
    __typeof__(&sceMp4_D2871F1C) pause=module_get_func_export(0x8feacabd,0xd2871f1c);
    __typeof__(&sceMp4_C05DFF01) stop=module_get_func_export(0x8feacabd,0xc05dff01);
    assert(resume==sceMp4_CB91CEBC && pause==sceMp4_D2871F1C && stop==sceMp4_C05DFF01);
    resume(0);pause(0);assert(!stop(0));resume(UINT32_MAX);pause(UINT32_MAX);assert(stop(UINT32_MAX)<0);
    Source s={.data=codec_audio,.data_size=sizeof(codec_audio),.low_allocations=true};SceAvPlayerFileReplacement io=io_for(&s);Mp4Allocator a=allocator_for(&s);
    uint32_t count=0;uint64_t duration=0;
    s.handle=sceMp4OpenFile("owned",&io,&a,0,0,0,0);assert(s.handle);
    pause(s.handle);resume(s.handle);assert(!s.reads && !stop(s.handle));
    assert(sceMp4StartFileStreaming(s.handle,&count,&duration)<0 && !s.reads);
    assert(!sceMp4CloseFile(s.handle) && s.allocations==s.frees);
    s=(Source){.data=codec_audio,.data_size=sizeof(codec_audio),.low_allocations=true};io=io_for(&s);a=allocator_for(&s);
    s.handle=sceMp4OpenFile("owned",&io,&a,0,0,0,0);assert(s.handle);
    pause(s.handle); /* no effect before preparation */
    assert(!sceMp4StartFileStreaming(s.handle,&count,&duration) && !sceMp4EnableStream(s.handle,0,1));
    unsigned reads=s.reads;unsigned char unit[52]={0},saved[52];
    assert(!stop(s.handle) && !sceMp4GetNextUnit(s.handle,unit) && s.reads==reads);
    memcpy(saved,unit,52);pause(s.handle);
    assert(!memcmp(saved,unit,52) && !sceMp4GetNextUnit(s.handle,unit) && s.reads>reads);
    resume(s.handle);assert(!sceMp4Reset(s.handle));reads=s.reads;
    assert(sceMp4GetNextUnit(s.handle,unit)<0 && s.reads==reads);
    assert(!sceMp4CloseFile(s.handle) && s.allocations==s.frees);pause(s.handle);resume(s.handle);assert(stop(s.handle)<0);
    for(unsigned action=1;action<=3;++action) {
        s=(Source){.data=codec_audio,.data_size=sizeof(codec_audio),.low_allocations=true};io=io_for(&s);a=allocator_for(&s);
        s.handle=sceMp4OpenFile("owned",&io,&a,0,0,0,0);assert(s.handle);
        assert(!sceMp4StartFileStreaming(s.handle,&count,&duration) && !sceMp4EnableStream(s.handle,0,1));
        pause(s.handle);resume(s.handle); /* discard warm bytes without bypassing the next fill */
        if(action<3) {
            s.reader_action=action;memset(unit,0,52);memcpy(saved,unit,52);
            int result=sceMp4GetNextUnit(s.handle,unit);
            assert(action==1?result==0:result<0);
            if(action==2)assert(!memcmp(unit,saved,52));
        } else {
            pthread_barrier_t gate;assert(!pthread_barrier_init(&gate,NULL,2));s.gate=&gate;
            pthread_t thread;assert(!pthread_create(&thread,NULL,stopped_next,&s));
            (void)pthread_barrier_wait(&gate);
            assert(!stop(s.handle) && sceMp4CloseFile(s.handle)<0 && !s.closes);
            (void)pthread_barrier_wait(&gate);assert(!pthread_join(thread,NULL));
            assert(!pthread_barrier_destroy(&gate));s.gate=NULL;
        }
        assert(!sceMp4CloseFile(s.handle) && s.allocations==s.frees && !SceMp4_finish());
    }
}
static void containing_file_tests(void)
{
    unsigned char data[sizeof(codec_audio)+8];memcpy(data,codec_audio,sizeof(codec_audio));
    memcpy(data+sizeof(codec_audio),"garbage!",8);
    size_t metadata_end=0;
    for(size_t i=4;i+4<sizeof(codec_audio);++i)
        if(!memcmp(data+i,"mdat",4)) {metadata_end=i-4;break;}
    assert(metadata_end);
    for (unsigned direct=0;direct<2;++direct) {
        Source s={.data=data,.data_size=sizeof(data),.low_allocations=true};
        if(direct) {s.advertised_size=UINT64_C(0x100000000)+sizeof(data);s.read_end_limit=metadata_end;}
        SceAvPlayerFileReplacement io=io_for(&s);Mp4Allocator a=allocator_for(&s);
        uint32_t h=sceMp4OpenFile(direct?"http://owned":"owned",&io,&a,0,0,0,0),count=0;
        uint64_t duration=0;assert(h && !sceMp4StartFileStreaming(h,&count,&duration) && count==1 && duration==200);
        s.read_end_limit=0;
        assert(!sceMp4EnableStream(h,0,1));unsigned char unit[52]={0},payload[8]={0};
        assert(!sceMp4GetNextUnit(h,unit) && unit_word(unit,8)==3);
        assert(!sceMp4GetNextUnitData(h,payload) && !memcmp(payload,"ONE",3));
        assert(!sceMp4CloseFile(h) && s.opens==1 && s.closes==1 && s.allocations==s.frees);
    }
}
int main(int argc,char **argv)
{
    if(argc==5 && !strcmp(argv[2],"references"))return references_file(argv[1],argv[3],argv[4]);
    if(argc==2)return stream_file(argv[1],false);
    if(argc==3 && !strcmp(argv[2],"metadata"))return metadata_file(argv[1]);
    if(argc==3 && !strcmp(argv[2],"default"))return stream_file(argv[1],true);
    assert(argc==1);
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
    start_race_test();start_duration_tests();unit_tests();metadata_tests();reference_tests();reference_two_track_tests();jump_tests();reader_control_tests();enabled_stream_tests();containing_file_tests();unit_call_trace_tests();trace_budget_tests();stream_info_trace_tests();
    Source concurrent={0};pthread_t threads[4];
    for(unsigned i=0;i<4;++i)assert(!pthread_create(&threads[i],NULL,parallel,&concurrent));
    for(unsigned i=0;i<4;++i)assert(!pthread_join(threads[i],NULL));
    assert(concurrent.opens==concurrent.closes && concurrent.allocations==concurrent.frees && !SceMp4_finish());
    next_handle=INT32_MAX;assert(!opened("owned",NULL,NULL,0,0,0,0) && !SceMp4_finish());
    assert(default_opens==default_closes);puts("MP4 guest Open/Close and teardown guard: PASS");return 0;
}
