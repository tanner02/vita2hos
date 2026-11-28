#include <switch.h>
#include <inttypes.h>
#include <string.h>
#include <stdlib.h>
#include <stdatomic.h>
#undef st_ctime
#undef st_atime
#undef st_mtime
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include "module.h"
#include "media_probe.h"
#include "guest_memory.h"
#include "modules/SceMp4.h"

#define MP4_FILES 16
#define MP4_PATH 1024
typedef struct {
    uint32_t configuration[4];
    Mp4Session *session;
    SceAvPlayerFileReplacement file;
    Mp4Allocator allocator;
    SceUID fd;
    atomic_uint references;
    bool custom_allocator;
    char path[MP4_PATH];
} Mp4File;
typedef struct {enum {FREE,OPENING,LIVE,OPERATING,CLOSING} state;uint32_t handle;Mp4File *file;} Mp4Slot;
static Mutex files_guard;
static Mp4Slot files[MP4_FILES];
static atomic_uint active_files;
static uint32_t next_handle=1;
_Static_assert(ATOMIC_INT_LOCK_FREE==2,"MP4 file references need lock-free counters");
static void drop_file(Mp4File *f)
{
    if(atomic_fetch_sub_explicit(&f->references,1,memory_order_acq_rel)==1) {
        free(f);atomic_fetch_sub(&active_files,1);
    }
}
static void *native_allocate(void *object,uint32_t alignment,uint32_t size)
{
    (void)object;(void)alignment;return malloc(size);
}
static void native_deallocate(void *object,void *data) {(void)object;free(data);}
static int default_open(void *object,const char *path)
{
    Mp4File *f=object;f->fd=sceIoOpen(path,SCE_O_RDONLY,0);return f->fd<0?-1:0;
}
static int default_close(void *object)
{
    Mp4File *f=object;SceUID fd=f->fd;f->fd=-1;return sceIoClose(fd);
}
static int default_read(void *object,uint8_t *data,uint64_t offset,uint32_t size)
{
    Mp4File *f=object;return offset>INT64_MAX?-1:sceIoPread(f->fd,data,size,(SceOff)offset);
}
static uint64_t default_size(void *object)
{
    Mp4File *f=object;SceIoStat info;
    return sceIoGetstatByFd(f->fd,&info)<0 || info.st_size<0?0:(uint64_t)info.st_size;
}
static void *guest_allocate(void *object,uint32_t alignment,uint32_t size)
{
    Mp4File *f=object;void *p=f->allocator.allocate(f->allocator.object,alignment,size);
    if(p && f->custom_allocator && !guest_memory_range(p,size,GUEST_MEMORY_READ|GUEST_MEMORY_WRITE)) {
        /* Do not initialize an unmapped/undersized allocator result or pass
         * an invalid pointer to another guest callback. */
        media_probe_record("MP4_INVALID_ALLOCATION address=0x%08" PRIxPTR " size=%" PRIu32,(uintptr_t)p,size);
        return NULL;
    }
    if(p)atomic_fetch_add(&f->references,1);
    return p;
}
static void guest_deallocate(void *object,void *data)
{
    Mp4File *f=object;f->allocator.deallocate(f->allocator.object,data);drop_file(f);
}
static uint32_t open_file(const char *path,const SceAvPlayerFileReplacement *file,
    const Mp4Allocator *allocator,const uint32_t configuration[4])
{
    char copy[MP4_PATH];
    if(!guest_memory_string(copy,sizeof(copy),path))return 0;
    SceAvPlayerFileReplacement io={0};Mp4Allocator a={0};
    if(file) {
        if(!guest_memory_range(file,sizeof(*file),GUEST_MEMORY_READ))return 0;
        memcpy(&io,file,sizeof(io));
        if(!guest_memory_function((uintptr_t)io.open) || !guest_memory_function((uintptr_t)io.close) ||
            !guest_memory_function((uintptr_t)io.readOffset) || !guest_memory_function((uintptr_t)io.size))return 0;
    }
    if(allocator) {
        if(!guest_memory_range(allocator,sizeof(*allocator),GUEST_MEMORY_READ))return 0;
        memcpy(&a,allocator,sizeof(a));
        if(!guest_memory_function((uintptr_t)a.allocate) || !guest_memory_function((uintptr_t)a.deallocate))return 0;
    }
    Mp4File *f=calloc(1,sizeof(*f));if(!f)return 0;
    atomic_init(&f->references,1);
    mutexLock(&files_guard);
    Mp4Slot *slot=NULL;
    if(next_handle<INT32_MAX && atomic_load(&active_files)<MP4_FILES)
        for(unsigned i=0;i<MP4_FILES;++i)if(files[i].state==FREE) {slot=&files[i];break;}
    if(slot) {atomic_fetch_add(&active_files,1);slot->state=OPENING;slot->file=f;slot->handle=next_handle++;}
    mutexUnlock(&files_guard);
    if(!slot){free(f);return 0;}
    /* OPENING is invisible to CloseFile. No registry lock is held across
     * file or allocation callbacks, including reentrant guest calls. */
    memcpy(f->path,copy,strlen(copy)+1);memcpy(f->configuration,configuration,sizeof(f->configuration));
    f->file=io;f->allocator=allocator?a:(Mp4Allocator){NULL,native_allocate,native_deallocate};
    f->custom_allocator=allocator!=NULL;f->fd=-1;
    if(!file)io=(SceAvPlayerFileReplacement){f,default_open,default_close,default_read,default_size};
    Mp4Allocator proxy={f,guest_allocate,guest_deallocate};
    Mp4SessionResult result=mp4_session_connect(f->path,&io,&proxy,&f->session);
    mutexLock(&files_guard);
    uint32_t handle=0;
    if(result==MP4_SESSION_OK) {slot->state=LIVE;handle=slot->handle;}
    else memset(slot,0,sizeof(*slot));
    mutexUnlock(&files_guard);
    if(!handle)drop_file(f);
    return handle;
}
EXPORT(SceMp4,0x05474AF0,uint32_t,sceMp4OpenFile,const char *path,
    const SceAvPlayerFileReplacement *file,const Mp4Allocator *allocator,
    uint32_t configuration3,uint32_t configuration4,uint32_t configuration5,uint32_t configuration6)
{
    uint32_t configuration[]={configuration3,configuration4,configuration5,configuration6};
    uint32_t handle=open_file(path,file,allocator,configuration);
    media_probe_record("MP4_OPEN_RESULT result=0x%08" PRIx32 " caller=0x%08" PRIxPTR
        " configuration=%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32,
        handle,(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)),
        configuration3,configuration4,configuration5,configuration6);
    return handle;
}
EXPORT(SceMp4,0x920623C8,int,sceMp4CloseFile,uint32_t handle)
{
    mutexLock(&files_guard);
    Mp4Slot *slot=NULL;
    for(unsigned i=0;i<MP4_FILES;++i)if(files[i].state==LIVE && files[i].handle==handle) {slot=&files[i];break;}
    Mp4File *f=slot?slot->file:NULL;
    if(slot)slot->state=CLOSING;
    mutexUnlock(&files_guard);
    /* Only negative failure is confirmed by the caller, not a private Sony
     * error family. Do not invent MP4 error constants. */
    if(!f)return -1;
    Mp4SessionResult result=mp4_session_close(&f->session);
    mutexLock(&files_guard);
    if(result==MP4_SESSION_BUSY)slot->state=LIVE;
    else memset(slot,0,sizeof(*slot));
    mutexUnlock(&files_guard);
    /* A callback may try to close its busy session. Its ownership was not
     * consumed, so keep the handle available for a later real close. */
    if(result!=MP4_SESSION_BUSY)drop_file(f);
    return result==MP4_SESSION_OK?0:-1;
}
EXPORT(SceMp4,0x30E49E4D,int,sceMp4StartFileStreaming,uint32_t handle,uint32_t *stream_count,uint64_t *duration)
{
    if(!guest_memory_range(stream_count,sizeof(*stream_count),GUEST_MEMORY_WRITE) ||
       !guest_memory_range(duration,sizeof(*duration),GUEST_MEMORY_WRITE))return -1;
    mutexLock(&files_guard);
    Mp4Slot *slot=NULL;
    for(unsigned i=0;i<MP4_FILES;++i)if(files[i].state==LIVE && files[i].handle==handle) {slot=&files[i];break;}
    Mp4File *f=slot?slot->file:NULL;
    if(slot)slot->state=OPERATING;
    mutexUnlock(&files_guard);
    if(!f)return -1;
    /* OPERATING pins the owner without holding a registry lock across read
     * callbacks. Reentrant/concurrent Start or Close cannot consume it. */
    Mp4SessionResult result=mp4_session_prepare(f->session);
    const Mp4Movie *movie=result==MP4_SESSION_OK?mp4_session_movie(f->session):NULL;
    uint64_t ticks=UINT64_MAX;
    bool valid=movie && movie->track_count && !movie->duration_unknown &&
        mp4_time_rescale_u64(movie->duration,movie->timescale,10000,MP4_TIME_FLOOR,&ticks) && ticks<=INT64_MAX;
    if(valid) {uint32_t count=movie->track_count;memcpy(stream_count,&count,sizeof(count));}
    else ticks=UINT64_MAX;
    /* The provider always publishes the duration, including its -1 failure
     * sentinel; failed preparation must not publish partial stream counts. */
    memcpy(duration,&ticks,sizeof(ticks));
    mutexLock(&files_guard);slot->state=LIVE;mutexUnlock(&files_guard);
    return valid?0:-1;
}
int SceMp4_finish(void)
{
    mutexLock(&files_guard);int result=atomic_load(&active_files)?-1:0;
    mutexUnlock(&files_guard);return result;
}
EXPORT(SceMp4,0x7B4832FE,void,sceMp4ReleaseBuffer,uint32_t handle,void *unit)
{
    (void)handle;
    /* The inspected provider clears only its three-word prefix and does not
     * access the file owner. Do not require a live handle or free a packet. */
    if(!guest_memory_range(unit,12,GUEST_MEMORY_WRITE)) {
        media_probe_record("MP4_INVALID_RELEASE_RECORD address=0x%08" PRIxPTR,(uintptr_t)unit);
        return;
    }
    memset(unit,0,12);
}
/* These three exports tail-call constant -1 functions in the inspected
 * provider. Preserve its unsupported result rather than trapping an import
 * or advertising an effect. Their input registers are not consumed. */
EXPORT(SceMp4,0x94E1305D,int,sceMp4_94E1305D,void) {return -1;}
EXPORT(SceMp4,0xEFE299C9,int,sceMp4_EFE299C9,void) {return -1;}
EXPORT(SceMp4,0xA870587F,int,sceMp4_A870587F,void) {return -1;}
EXPORT(SceMp4,0xA7C09746,uint64_t,sceMp4PTSToTime,uint64_t value)
{
    return value/UINT64_C(90000);
}
EXPORT(SceMp4,0x6B69F900,uint64_t,sceMp4TimeToPTS,uint64_t value)
{
    /* The original multiplies in two words before dividing. Unsigned wrap
     * is observable and must precede division; replacing this with value*9
     * or a checked ISO timeline rescale would change its large-input result. */
    return (value*UINT64_C(90000))/UINT64_C(10000);
}
DECLARE_LIBRARY(SceMp4,0x8FEACABD);
