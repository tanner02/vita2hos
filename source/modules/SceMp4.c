#include <switch.h>
#include <inttypes.h>
#include <stdio.h>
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
#ifdef __SWITCH__
#include "media_perf.h"
static MediaPerfBudget mp4_read_perf,mp4_unit_perf;
static MediaPerfBudget mp4_io_cadence;
static _Thread_local bool mp4_perf_unit;
#endif
#include "guest_memory.h"
#include "guest_stack_candidates.h"
#include "mp4_bits.h"
#include "modules/SceMp4.h"

#define MP4_FILES 16
#define MP4_PATH 1024
#define MP4_UNIT_BYTES (16u<<20)
enum {TRACE_START,TRACE_INFO,TRACE_ENABLE,TRACE_RESET,TRACE_JUMP,TRACE_UNIT,TRACE_REF2,TRACE_REF3,TRACE_DATA,TRACE_CLOSE,
      TRACE_FILE_OPEN,TRACE_FILE_CLOSE,TRACE_FILE_READ,TRACE_FILE_SIZE,TRACE_OPS};
static atomic_uint unit_calls[3];
static void trace_unit_call(unsigned op,uint32_t handle,const void *unit,uintptr_t caller)
{
    if(!media_probe_active())return;
    unsigned n=atomic_load_explicit(&unit_calls[op],memory_order_relaxed);
    while(n<4)if(atomic_compare_exchange_weak_explicit(&unit_calls[op],&n,n+1,memory_order_relaxed,memory_order_relaxed)) {
        /* Entry evidence includes calls rejected before a file operation can
         * start. Never inspect the supplied unit pointer for diagnostics. */
        media_probe_record("MP4_UNIT_CALL op=%u handle=0x%08" PRIx32 " unit=%p caller=0x%08" PRIxPTR,op,handle,unit,caller);
        break;
    }
}
typedef struct Mp4UnitBuffer {struct Mp4UnitBuffer *next;void *data;} Mp4UnitBuffer;
typedef struct {
    uint32_t configuration[4];
    Mp4Session *session;
    Mp4ReadControl *read_control;
    atomic_bool streaming_prepared;
    bool trace_enabled;
    uint8_t trace_count[TRACE_OPS];
    uint32_t trace_errors,trace_ends;
    uint32_t trace_info_seen[2];
    bool trace_info_stack;
    SceAvPlayerFileReplacement file;
    Mp4Allocator allocator;
    SceUID fd;
    atomic_uint references;
    bool custom_allocator;
    char path[MP4_PATH];
    uint32_t enabled,delivered[MP4_MAX_TRACKS],buffer_bytes;
    bool bootstrap[MP4_MAX_TRACKS];
    Mp4Packet *pending[MP4_MAX_TRACKS];
    Mp4CodecConfig *codec[MP4_MAX_TRACKS];
    Mp4UnitBuffer *buffers;
    void *last_unit;
#ifdef __SWITCH__
    uint64_t perf_units,perf_unit_bytes,perf_reads,perf_read_bytes,perf_read_us;
#endif
} Mp4File;

/* Called only by the serialized owner operation; controls never touch it.
 * Bound each operation to four initial records plus its first error/EOF. */
static bool trace_file(Mp4File *f,unsigned op,int result)
{
    if(!f->trace_enabled)return false;
    uint32_t bit=UINT32_C(1)<<op;
    bool changed=(result<0 && !(f->trace_errors&bit)) || (result>0 && !(f->trace_ends&bit));
    if(result<0)f->trace_errors|=bit;
    if(result>0)f->trace_ends|=bit;
    if(f->trace_count[op]<4) {++f->trace_count[op];return true;}
    return changed;
}
typedef struct {enum {FREE,OPENING,LIVE,OPERATING,CLOSING} state;uint32_t handle;Mp4File *file;} Mp4Slot;
static Mutex files_guard;
static Mp4Slot files[MP4_FILES];
static atomic_uint active_files;
static uint32_t next_handle=1;
_Static_assert(ATOMIC_INT_LOCK_FREE==2,"MP4 file references need lock-free counters");
static void drop_file(Mp4File *f)
{
    if(atomic_fetch_sub_explicit(&f->references,1,memory_order_acq_rel)==1) {
        mp4_read_control_destroy(f->read_control);free(f);atomic_fetch_sub(&active_files,1);
    }
}
static void *native_allocate(void *object,uint32_t alignment,uint32_t size)
{
    (void)object;
    if(!alignment || (alignment&(alignment-1)))return NULL;
    if(alignment<=_Alignof(max_align_t))return malloc(size);
    if(size>UINT32_MAX-(alignment-1))return NULL;
    size_t rounded=((size_t)size+alignment-1)&~((size_t)alignment-1);
    return aligned_alloc(alignment,rounded);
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
/* Preserve the guest callback ABI and object unchanged. This boundary records
 * raw I/O outcomes; it does not retry, reinterpret or suppress failures. */
static int mp4_source_open(void *object,const char *path)
{
    Mp4File *f=object;int result=f->file.open(f->file.objectPointer,path);
    if(trace_file(f,TRACE_FILE_OPEN,result<0?-1:0))media_probe_record("MP4_FILE_OPEN_RESULT path=%.192s result=%d",f->path,result);
    return result;
}
static int mp4_source_close(void *object)
{
    Mp4File *f=object;int result=f->file.close(f->file.objectPointer);
    if(trace_file(f,TRACE_FILE_CLOSE,result<0?-1:0))media_probe_record("MP4_FILE_CLOSE_RESULT result=%d",result);
    return result;
}
static int mp4_source_read(void *object,uint8_t *data,uint64_t offset,uint32_t size)
{
    Mp4File *f=object;
#ifdef __SWITCH__
    uint64_t start=mp4_perf_unit?media_perf_begin():0;
#endif
    int result=f->file.readOffset(f->file.objectPointer,data,offset,size);
#ifdef __SWITCH__
    uint64_t end=media_perf_tick(start);unsigned call;
    if(start) {
        ++f->perf_reads;f->perf_read_us+=media_perf_us(start,end);
        if(result>0 && (uint32_t)result<=size)f->perf_read_bytes+=(uint32_t)result;
    }
    if(media_perf_claim(&mp4_read_perf,start,end,false,&call))
        media_perf_record("MP4_READ_PERF call=%u offset=%" PRIu64 " requested=%u result=%d read_us=%" PRIu64,
            call,offset,size,result,media_perf_us(start,end));
#endif
    int event=result<0 || (uint32_t)result>size?-1:result==0?1:0;
    if(trace_file(f,TRACE_FILE_READ,event))media_probe_record("MP4_FILE_READ_RESULT offset=%" PRIu64 " requested=%" PRIu32
        " result=%d destination=0x%08" PRIxPTR " callback=0x%08" PRIxPTR " object=0x%08" PRIxPTR,
        offset,size,result,(uintptr_t)data,(uintptr_t)f->file.readOffset,(uintptr_t)f->file.objectPointer);
    return result;
}
static uint64_t mp4_source_size(void *object)
{
    Mp4File *f=object;uint64_t result=f->file.size(f->file.objectPointer);
    if(trace_file(f,TRACE_FILE_SIZE,0))media_probe_record("MP4_FILE_SIZE_RESULT bytes=%" PRIu64,result);
    return result;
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
static Mp4Slot *begin_operation(uint32_t handle)
{
    mutexLock(&files_guard);Mp4Slot *slot=NULL;
    for(unsigned i=0;i<MP4_FILES;++i)if(files[i].state==LIVE && files[i].handle==handle) {slot=&files[i];break;}
    if(slot)slot->state=OPERATING;
    mutexUnlock(&files_guard);return slot;
}
static void end_operation(Mp4Slot *slot)
{
    mutexLock(&files_guard);slot->state=LIVE;mutexUnlock(&files_guard);
}
static Mp4File *pin_reader_control(uint32_t handle)
{
    mutexLock(&files_guard);Mp4File *f=NULL;
    for(unsigned i=0;i<MP4_FILES;++i)if(files[i].handle==handle && (files[i].state==LIVE || files[i].state==OPERATING)) {
        f=files[i].file;atomic_fetch_add_explicit(&f->references,1,memory_order_relaxed);break;
    }
    mutexUnlock(&files_guard);return f;
}
EXPORT(SceMp4,0xCB91CEBC,void,sceMp4_CB91CEBC,uint32_t handle)
{
    Mp4File *f=pin_reader_control(handle);if(!f)return;
    if(atomic_load_explicit(&f->streaming_prepared,memory_order_acquire))mp4_read_control_resume(f->read_control);
    drop_file(f);
}
EXPORT(SceMp4,0xD2871F1C,void,sceMp4_D2871F1C,uint32_t handle)
{
    Mp4File *f=pin_reader_control(handle);if(!f)return;
    if(atomic_load_explicit(&f->streaming_prepared,memory_order_acquire))mp4_read_control_pause(f->read_control);
    drop_file(f);
}
EXPORT(SceMp4,0xC05DFF01,int,sceMp4_C05DFF01,uint32_t handle)
{
    if(!handle)return 0;
    Mp4File *f=pin_reader_control(handle);if(!f)return -1;
    mp4_read_control_stop(f->read_control);drop_file(f);return 0;
}
static void release_stream_storage(Mp4File *f)
{
    for(unsigned i=0;i<MP4_MAX_TRACKS;++i) {
        mp4_packet_release(&f->pending[i]);mp4_codec_config_release(&f->codec[i]);
    }
    while(f->buffers) {
        Mp4UnitBuffer *buffer=f->buffers;f->buffers=buffer->next;
        guest_deallocate(f,buffer->data);free(buffer);
    }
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
    f->read_control=mp4_read_control_create();if(!f->read_control) {free(f);return 0;}
    atomic_init(&f->references,1);
    atomic_init(&f->streaming_prepared,false);
    f->trace_enabled=media_probe_active();
    mutexLock(&files_guard);
    Mp4Slot *slot=NULL;
    if(next_handle<INT32_MAX && atomic_load(&active_files)<MP4_FILES)
        for(unsigned i=0;i<MP4_FILES;++i)if(files[i].state==FREE) {slot=&files[i];break;}
    if(slot) {atomic_fetch_add(&active_files,1);slot->state=OPENING;slot->file=f;slot->handle=next_handle++;}
    mutexUnlock(&files_guard);
    if(!slot){mp4_read_control_destroy(f->read_control);free(f);return 0;}
    /* OPENING is invisible to CloseFile. No registry lock is held across
     * file or allocation callbacks, including reentrant guest calls. */
    memcpy(f->path,copy,strlen(copy)+1);memcpy(f->configuration,configuration,sizeof(f->configuration));
    f->allocator=allocator?a:(Mp4Allocator){NULL,native_allocate,native_deallocate};
    f->custom_allocator=allocator!=NULL;f->fd=-1;
    if(!file)io=(SceAvPlayerFileReplacement){f,default_open,default_close,default_read,default_size};
    f->file=io;
    SceAvPlayerFileReplacement observed={f,mp4_source_open,mp4_source_close,mp4_source_read,mp4_source_size};
    Mp4Allocator proxy={f,guest_allocate,guest_deallocate};
    Mp4SessionResult result=mp4_session_connect_controlled(f->path,&observed,&proxy,f->read_control,&f->session);
    media_probe_record("MP4_CONNECT_RESULT handle=0x%08" PRIx32 " path=%.192s session_result=%u custom_io=%u custom_allocator=%u",
        slot->handle,f->path,(unsigned)result,(unsigned)(file!=NULL),(unsigned)f->custom_allocator);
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
    if(trace_file(f,TRACE_CLOSE,result==MP4_SESSION_OK?0:-1))
        media_probe_record("MP4_CLOSE_RESULT handle=0x%08" PRIx32 " session_result=%u",handle,(unsigned)result);
    mutexLock(&files_guard);
    if(result==MP4_SESSION_BUSY)slot->state=LIVE;
    else memset(slot,0,sizeof(*slot));
    mutexUnlock(&files_guard);
    /* A callback may try to close its busy session. Its ownership was not
     * consumed, so keep the handle available for a later real close. */
    if(result!=MP4_SESSION_BUSY) {release_stream_storage(f);drop_file(f);}
    return result==MP4_SESSION_OK?0:-1;
}
EXPORT(SceMp4,0x30E49E4D,int,sceMp4StartFileStreaming,uint32_t handle,uint32_t *stream_count,uint64_t *duration)
{
    if(!guest_memory_range(stream_count,sizeof(*stream_count),GUEST_MEMORY_WRITE) ||
       !guest_memory_range(duration,sizeof(*duration),GUEST_MEMORY_WRITE))return -1;
    Mp4Slot *slot=begin_operation(handle);
    Mp4File *f=slot?slot->file:NULL;
    if(!f)return -1;
    /* OPERATING pins the owner without holding a registry lock across read
     * callbacks. Reentrant/concurrent Start or Close cannot consume it. */
    Mp4SessionResult result=mp4_session_prepare_enabled(f->session);
    const Mp4Movie *movie=result==MP4_SESSION_OK?mp4_session_movie(f->session):NULL;
    uint64_t ticks=UINT64_MAX;
    bool valid=movie && movie->track_count && !movie->duration_unknown &&
        mp4_time_rescale_u64(movie->duration,movie->timescale,10000,MP4_TIME_FLOOR,&ticks) && ticks<=INT64_MAX;
    if(valid) {uint32_t count=movie->track_count;memcpy(stream_count,&count,sizeof(count));atomic_store_explicit(&f->streaming_prepared,true,memory_order_release);}
    else ticks=UINT64_MAX;
    /* The provider always publishes the duration, including its -1 failure
     * sentinel; failed preparation must not publish partial stream counts. */
    memcpy(duration,&ticks,sizeof(ticks));
    if(trace_file(f,TRACE_START,valid?0:-1))
        media_probe_record("MP4_START_RESULT handle=0x%08" PRIx32 " result=%d prepare=%u tracks=%u duration=%" PRIu64,
            handle,valid?0:-1,(unsigned)result,movie?movie->track_count:0,ticks);
    end_operation(slot);return valid?0:-1;
}
static bool codec_for(Mp4File *f,uint32_t track,uint32_t description,Mp4CodecView *view)
{
    if(f->codec[track] && mp4_codec_config_view(f->codec[track],view) && view->description_index==description)return true;
    Mp4CodecConfig *config=NULL;
    if(mp4_session_codec_config(f->session,track,description,&config)!=MP4_SESSION_OK)return false;
    Mp4CodecView current,previous;
    if(!mp4_codec_config_view(config,&current)) {mp4_codec_config_release(&config);return false;}
    bool same=f->codec[track] && mp4_codec_config_view(f->codec[track],&previous) &&
        previous.kind==current.kind && previous.size==current.size &&
        (!current.size || !memcmp(previous.data,current.data,current.size));
    if(same && current.kind==MP4_CODEC_AVC)
        same=previous.metadata.avc.width==current.metadata.avc.width && previous.metadata.avc.height==current.metadata.avc.height;
    mp4_codec_config_release(&f->codec[track]);f->codec[track]=config;
    if(!same)f->bootstrap[track]=true;
    *view=current;return true;
}
static uint8_t raised_level(uint8_t level)
{
    if((level>=10 && level<=12) || level==20 || level==21)return (uint8_t)(level+1);
    if(level==13)return 20;
    if(level==22)return 30;
    if(level==30 || level==31)return 32;
    if(level==32)return 40;
    return level;
}
static uint32_t level_dpb(uint8_t level)
{
    switch(level) {
    case 10:return 396;case 11:return 900;
    case 12:case 13:case 20:return 2376;
    case 21:return 4752;case 22:case 30:return 8100;
    case 31:return 18000;case 32:return 20480;
    case 40:case 41:return 32768;case 42:return 34816;
    case 50:return 110400;case 51:return 184320;
    default:return 0;
    }
}
static void video_limits(const Mp4AvcSps *sps,uint32_t signaled,uint32_t *level,uint32_t *buffering)
{
    uint64_t maps=(uint64_t)(sps->coded_width/16)*(sps->coded_height/(sps->frame_mbs_only?16:32));
    uint32_t inferred=maps?(uint32_t)(level_dpb(sps->level)/maps):0;
    if(inferred>15)inferred=15;
    uint8_t result=sps->level;
    uint32_t count=inferred;
    if(!signaled) {
        if(count<sps->max_ref_frames) {count=sps->max_ref_frames;result=raised_level(result);}
    } else if(signaled<=inferred) {
        count=signaled;if(signaled<inferred)result=raised_level(result);
    }
    if(count==1)result=raised_level(result);
    *level=result;*buffering=count;
}
static bool metadata_skip(Mp4Bits *bits,unsigned count)
{
    uint32_t ignored;
    while(count) {unsigned n=count>32?32:count;if(!mp4_bits_read(bits,n,&ignored))return false;count-=n;}
    return true;
}
static bool metadata_hrd(Mp4Bits *bits)
{
    uint32_t count,value;
    if(!mp4_bits_ue(bits,&count) || count>31 || !metadata_skip(bits,8))return false;
    for(uint32_t i=0;i<=count;++i)
        if(!mp4_bits_ue(bits,&value) || !mp4_bits_ue(bits,&value) || !metadata_skip(bits,1))return false;
    return metadata_skip(bits,20);
}
/* Compatibility projection only: the provider's VUI reader consumes raw EBSP,
 * uses integral ratios for table IDs, and skips eight raw timing bytes before
 * two one-byte reads when aspect_idc is nonzero. The standard SPS parser stays
 * independent. Truncated legacy reads leave safe default fields, never read
 * beyond this SPS into the next parameter set or unrelated allocator memory. */
static void metadata_vui(const uint8_t *nal,size_t size,const Mp4AvcSps *sps,uint64_t *aspect,uint32_t *buffering)
{
    *aspect=0;*buffering=0;
    if(!sps->vui_present || sps->vui_byte>=size)return;
    Mp4Bits bits={.data=nal,.size=size,.position=sps->vui_byte};uint32_t flag,value,idc=0;
    if(!metadata_skip(&bits,sps->vui_bit))return;
#define META_R(n,v) do {uint32_t item;if(!mp4_bits_read(&bits,(n),&item))return;(v)=item;}while(0)
#define META_E(v) do {uint32_t item;if(!mp4_bits_ue(&bits,&item) || item>255)return;(v)=item;}while(0)
    META_R(1,flag);
    if(flag) {
        META_R(8,idc);
        if(idc==255) {
            uint32_t width,height;META_R(16,width);META_R(16,height);
            if(height) {volatile float ratio=(float)width/(float)height;volatile float scaled=ratio*1000000.0f;*aspect=(uint64_t)scaled;}
        } else if(idc<=16) {
            static const uint8_t integral_ratios[17]={1,1,1,0,1,1,2,1,2,2,1,1,1,1,1,1,2};
            *aspect=(uint64_t)integral_ratios[idc]*1000000;
        }
    }
    META_R(1,flag);if(flag && !metadata_skip(&bits,1))return;
    META_R(1,flag);
    if(flag) {if(!metadata_skip(&bits,4))return;META_R(1,flag);if(flag && !metadata_skip(&bits,24))return;}
    META_R(1,flag);if(flag) {META_E(value);META_E(value);}
    META_R(1,flag);
    if(flag) {
        if(!metadata_skip(&bits,idc?80:64) || !metadata_skip(&bits,1))return;
    }
    uint32_t nal_hrd,vcl_hrd;META_R(1,nal_hrd);if(nal_hrd && !metadata_hrd(&bits))return;
    META_R(1,vcl_hrd);if(vcl_hrd && !metadata_hrd(&bits))return;
    if((nal_hrd || vcl_hrd) && !metadata_skip(&bits,1))return;
    if(!metadata_skip(&bits,1))return;
    META_R(1,flag);
    if(flag) {
        if(!metadata_skip(&bits,1))return;
        for(unsigned i=0;i<6;++i) {META_E(value);}
        *buffering=value;
    }
#undef META_R
#undef META_E
}
static void metadata_word(unsigned char *record,unsigned at,uint32_t value) {memcpy(record+at,&value,4);}
static int stream_info(Mp4File *f,uint32_t index,unsigned char *record,bool named)
{
    const Mp4Movie *movie=mp4_session_movie(f->session);if(!movie || index>=movie->track_count)return -1;
    Mp4Sample sample;Mp4SessionResult peek;
    if(f->pending[index]) {Mp4PacketView packet;if(!mp4_packet_view(f->pending[index],&packet))return -1;sample=packet.sample;peek=MP4_SESSION_OK;}
    else peek=mp4_session_peek(f->session,index,&sample);
    if(peek!=MP4_SESSION_OK && peek!=MP4_SESSION_END)return -1;
    Mp4CodecView codec,cached;uint32_t description=peek==MP4_SESSION_OK?sample.description_index:1;
    if(peek==MP4_SESSION_END && f->codec[index] && mp4_codec_config_view(f->codec[index],&cached))description=cached.description_index;
    if(!codec_for(f,index,description,&codec))return -1;
    if(codec.kind==MP4_CODEC_AVC) {
        const uint8_t *data=codec.data;
        if(codec.size<8 || !(data[5]&31))return -1;
        uint32_t length=(uint32_t)data[6]<<8|data[7];Mp4AvcSps sps;
        if(length>codec.size-8 || mp4_avc_sps(data+8,length,&sps)!=MP4_SAMPLE_OK)return -1;
        uint32_t count,level,buffering;uint64_t movie_ticks,interval;
        if(!mp4_session_sample_count(f->session,index,&count) || !count || movie->duration_unknown ||
           !mp4_time_rescale_u64(movie->duration,movie->timescale,10000,MP4_TIME_FLOOR,&movie_ticks))return -1;
        uint64_t aspect;uint32_t legacy_buffering;metadata_vui(data+8,length,&sps,&aspect,&legacy_buffering);
        interval=movie_ticks/count;video_limits(&sps,legacy_buffering,&level,&buffering);
        metadata_word(record,0,0);metadata_word(record,4,1);
        metadata_word(record,8,codec.metadata.avc.width);metadata_word(record,12,codec.metadata.avc.height);
        metadata_word(record,16,sps.profile);metadata_word(record,20,level);
        metadata_word(record,24,sps.max_ref_frames);metadata_word(record,28,buffering);metadata_word(record,32,1u<<20);
        memcpy(record+40,&interval,8);
        if(sps.vui_present)memcpy(record+48,&aspect,8);
        else if(named) {
            /* The provider copies an uninitialized local in this case.
             * Keep a deterministic undefined-aspect value instead. */
            aspect=0;memcpy(record+48,&aspect,8);
        }
    } else {
        const Mp4AudioConfig *audio=&codec.metadata.audio;
        uint32_t rate=audio->sample_rate_fixed>>16,channels=audio->channels,bits=audio->sample_size;
        bool decoder_fields=true;
        if(!rate || !channels || !bits) {
            bits=16;
            if(!codec.size) {rate=48000;channels=2;decoder_fields=false;}
            else {
                if(codec.size<2)return -1;
                static const uint32_t rates[16]={96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350,0,0,0};
                const uint8_t *data=codec.data;rate=rates[((data[0]&7)<<1)|(data[1]>>7)];channels=(data[1]&0x7f)>>3;
            }
        }
        metadata_word(record,0,1);metadata_word(record,4,2);
        unsigned at=named?56:8;metadata_word(record,at,rate);metadata_word(record,at+4,bits);metadata_word(record,at+20,channels);
        if(decoder_fields) {
            metadata_word(record,at+8,audio->max_bitrate);metadata_word(record,at+12,audio->average_bitrate);
            metadata_word(record,at+16,audio->decoder_buffer_size);
        }
        /* With no DSI and no container format, the provider leaves codec
         * length/data and bitrate fields unpopulated. Do not copy stack data. */
        if(!decoder_fields)goto language;
    }
    if(codec.size<256) {
        if(named) {record[84]=(uint8_t)codec.size;if(codec.size)memcpy(record+85,codec.data,codec.size);}
        else {uint16_t length=(uint16_t)codec.size;memcpy(record+60,&length,2);if(codec.size)memcpy(record+62,codec.data,codec.size);}
    }
language:
    {
        unsigned at=named?80:56;uint16_t language=movie->tracks[index].language;
        record[at]=(uint8_t)(0x60+((language>>10)&31));record[at+1]=(uint8_t)(0x60+((language>>5)&31));
        record[at+2]=(uint8_t)(0x60+(language&31));record[at+3]=0;
    }
    return 0;
}
static void trace_stream_info(Mp4File *f,uint32_t handle,int32_t index,bool named,int result,
                              const unsigned char *record,uintptr_t caller)
{
    if(!f->trace_enabled)return;
    bool emit=trace_file(f,TRACE_INFO,result);
    /* Enumerating many tracks must not hide the first metadata for tracks
     * beyond the ordinary four-call allowance. The serialized owner protects
     * these two bounded masks; repeated queries retain the old trace budget. */
    if(!result && index>=0 && (uint32_t)index<MP4_MAX_TRACKS) {
        uint32_t bit=UINT32_C(1)<<(unsigned)index;
        if(!(f->trace_info_seen[named]&bit))emit=true;
        f->trace_info_seen[named]|=bit;
    }
    if(!emit)return;
    if(result) {
        media_probe_record("MP4_INFO_RESULT handle=0x%08" PRIx32 " index=%d named=%u result=%d caller=0x%08" PRIxPTR,
            handle,(int)index,(unsigned)named,result,caller);
        return;
    }
    uint32_t words[9],language;uint64_t interval,aspect;uint16_t bytes;
    memcpy(words,record,sizeof(words));memcpy(&interval,record+40,8);memcpy(&aspect,record+48,8);
    memcpy(&language,record+(named?80:56),4);
    if(named)bytes=record[84];else memcpy(&bytes,record+60,2);
    media_probe_record("MP4_INFO_RESULT handle=0x%08" PRIx32 " index=%d named=%u result=0 caller=0x%08" PRIxPTR
        " type=%" PRIu32 " codec=%" PRIu32 " w8=%" PRIu32 " w12=%" PRIu32 " w16=%" PRIu32
        " w20=%" PRIu32 " w24=%" PRIu32 " w28=%" PRIu32 " w32=%" PRIu32
        " interval=%" PRIu64 " aspect=%" PRIu64 " language=0x%08" PRIx32 " config_bytes=%u",
        handle,(int)index,(unsigned)named,caller,words[0],words[1],words[2],words[3],words[4],words[5],words[6],words[7],words[8],
        interval,aspect,language,(unsigned)bytes);
}
static int get_stream_info(uint32_t handle,int32_t index,void *info,bool named,uintptr_t caller,const void *frame)
{
    size_t size=named?344:320;
    if(index<0 || !guest_memory_range(info,size,GUEST_MEMORY_READ|GUEST_MEMORY_WRITE))return -1;
    Mp4Slot *slot=begin_operation(handle);if(!slot)return -1;
    unsigned char record[344];memcpy(record,info,size);
    int result=stream_info(slot->file,(uint32_t)index,record,named);
    if(!result)memcpy(info,record,size);
    trace_stream_info(slot->file,handle,index,named,result,record,caller);
    if(!result && slot->file->trace_enabled && !slot->file->trace_info_stack) {
        slot->file->trace_info_stack=true;
        media_probe_focus_current_thread();
        GuestStackCandidate candidates[16];size_t count=0;
        /* ARM32 stack words are not native return pointers in host64 tests.
         * Instrumented builds can also poison inter-frame stack padding. */
#if defined(__arm__) && !defined(__SANITIZE_ADDRESS__)
        count=guest_stack_candidates(frame,1024,candidates,16);
#else
        (void)frame;
#endif
        char line[480];int length=snprintf(line,sizeof(line),"MP4_INFO_STACK_CANDIDATES handle=0x%08" PRIx32 " index=%d count=%u",
            handle,(int)index,(unsigned)count);
        if(length>0 && (size_t)length<sizeof(line)) {
            size_t used=(size_t)length;
            for(size_t i=0;i<count;++i) {
                int added=snprintf(line+used,sizeof(line)-used," +%u:0x%08" PRIxPTR,candidates[i].offset,candidates[i].address);
                if(added<0 || (size_t)added>=sizeof(line)-used)break;
                used+=(size_t)added;
            }
            media_probe_record("%s",line);
        }
    }
    end_operation(slot);return result;
}
EXPORT(SceMp4,0xD5B26179,int,sceMp4_D5B26179,uint32_t handle,int32_t index,void *info)
{
    return get_stream_info(handle,index,info,false,(uintptr_t)__builtin_return_address(0),__builtin_frame_address(0));
}
EXPORT(SceMp4,0x8BE0E3D3,int,sceMp4GetStreamInfo,uint32_t handle,int32_t index,void *info)
{
    return get_stream_info(handle,index,info,true,(uintptr_t)__builtin_return_address(0),__builtin_frame_address(0));
}
EXPORT(SceMp4,0x609E57AD,int,sceMp4EnableStream,uint32_t handle,int32_t index,uint32_t enable)
{
    Mp4Slot *slot=begin_operation(handle);if(!slot)return -1;
    Mp4File *f=slot->file;const Mp4Movie *movie=mp4_session_movie(f->session);int result=-1;
    if(movie && index>=0 && (uint32_t)index<movie->track_count) {
        uint32_t bit=UINT32_C(1)<<(unsigned)index;
        if((uint8_t)enable && !(f->enabled&bit)) {
            Mp4Sample sample;Mp4SessionResult peek;
            if(f->pending[index]) {Mp4PacketView packet;if(!mp4_packet_view(f->pending[index],&packet))goto done;sample=packet.sample;peek=MP4_SESSION_OK;}
            else peek=mp4_session_peek(f->session,(uint32_t)index,&sample);
            Mp4CodecView view;
            if((peek!=MP4_SESSION_OK && peek!=MP4_SESSION_END) ||
               !codec_for(f,(uint32_t)index,peek==MP4_SESSION_OK?sample.description_index:1,&view))goto done;
        }
        if((uint8_t)enable)f->enabled|=bit;else f->enabled&=~bit;
        result=0;
    }
done:
    if(trace_file(f,TRACE_ENABLE,result))
        media_probe_record("MP4_ENABLE_RESULT handle=0x%08" PRIx32 " index=%d enable=%u result=%d mask=0x%08" PRIx32,
            handle,(int)index,(unsigned)(uint8_t)enable,result,f->enabled);
    end_operation(slot);return result;
}
EXPORT(SceMp4,0x40351E1A,int,sceMp4Reset,uint32_t handle)
{
    Mp4Slot *slot=begin_operation(handle);if(!slot)return -1;
    Mp4File *f=slot->file;const Mp4Movie *movie=mp4_session_movie(f->session);int result=f->enabled?-1:0;
    if(movie) {
        for(uint32_t i=0;i<movie->track_count;++i)if(f->enabled&(UINT32_C(1)<<i)) {
            mp4_packet_release(&f->pending[i]);
            if(mp4_session_reset(f->session,i)!=MP4_SESSION_OK)goto done;
            f->delivered[i]=0;
        }
        result=0;
    }
done:
    if(trace_file(f,TRACE_RESET,result))media_probe_record("MP4_RESET_RESULT handle=0x%08" PRIx32 " result=%d",handle,result);
    end_operation(slot);return result;
}
static uint32_t unit_word(const unsigned char *p,unsigned offset)
{
    uint32_t value;memcpy(&value,p+offset,4);return value;
}
static void trace_unit(Mp4File *f,uint32_t handle,unsigned op,int result,const unsigned char record[52])
{
#ifdef __SWITCH__
    uint64_t tick=media_perf_begin();
    if(tick) {
        ++f->perf_units;if(!result)f->perf_unit_bytes+=unit_word(record,8);
        unsigned sample;
        if(f->perf_units>=32 && !(f->perf_units&(f->perf_units-1)) && media_perf_claim(&mp4_io_cadence,tick,tick,true,&sample))
            media_perf_record("MP4_IO_CADENCE sample=%u handle=%u units=%" PRIu64 " unit_bytes=%" PRIu64 " reads=%" PRIu64 " read_bytes=%" PRIu64 " read_us=%" PRIu64,
                sample,handle,f->perf_units,f->perf_unit_bytes,f->perf_reads,f->perf_read_bytes,f->perf_read_us);
    }
#endif
    if(!trace_file(f,op,result))return;
    int64_t pts=0,dts=0;
    if(!result) {memcpy(&pts,record+0x10,8);memcpy(&dts,record+0x18,8);}
    media_probe_record("MP4_UNIT_RESULT handle=0x%08" PRIx32 " op=%u result=%d stream=%" PRIu32 " bytes=%" PRIu32 " pts=%" PRId64 " dts=%" PRId64,
        handle,op,result,result?UINT32_MAX:unit_word(record,44),result?0:unit_word(record,8),pts,dts);
}
static void unit_store(unsigned char *p,unsigned offset,uint32_t value) {memcpy(p+offset,&value,4);}
static bool ranges_overlap(const void *a,size_t size_a,const void *b,size_t size_b)
{
    uintptr_t x=(uintptr_t)a,y=(uintptr_t)b;
    return size_a>UINTPTR_MAX-x || size_b>UINTPTR_MAX-y ||
        (size_a && size_b && x<y+size_b && y<x+size_a);
}
/* Packet timing in the inspected provider rounds integer ticks to float,
 * multiplies by a float scale and truncates. Keep this private ABI separate
 * from the exact ISO timeline API. Explicit float stores prevent excess
 * precision or reassociation from changing the two rounding boundaries. */
static bool packet_ticks(int64_t value,uint32_t scale,int64_t *out)
{
    if(!scale || scale>INT32_MAX)return false;
    volatile float ratio=90000.0f/(float)scale;
    volatile double integer=(double)value;
    volatile float rounded=(float)integer;
    volatile float converted=rounded*ratio;
    double checked=converted;
    if(!(checked>=-9223372036854775808.0 && checked<9223372036854775808.0))return false;
    *out=(int64_t)converted;return true;
}
typedef struct {
    Mp4PacketView packet;Mp4CodecView codec;
    Mp4UnitBuffer *buffer;
    void *data;uint32_t capacity,needed;
    size_t prefix,payload;bool avc;
} Mp4PreparedUnit;
static void discard_unit(Mp4File *f,Mp4PreparedUnit *p)
{
    if(p->buffer) {guest_deallocate(f,p->buffer->data);free(p->buffer);p->buffer=NULL;}
}
static bool sample_times(Mp4Sample sample,uint32_t scale,int64_t *pts,int64_t *dts,int64_t *duration)
{
    int64_t composition;
    if(sample.dts>INT64_MAX || sample.pts<INT64_MIN+(int64_t)sample.dts || sample.duration>INT32_MAX ||
       !packet_ticks((int64_t)sample.dts,scale,dts) ||
       !packet_ticks(sample.pts-(int64_t)sample.dts,scale,&composition) ||
       !packet_ticks(sample.duration,scale,duration) ||
       (composition>0 && *dts>INT64_MAX-composition))return false;
    *pts=*dts+composition;return true;
}
static bool logical_index(Mp4File *f,uint32_t track,uint32_t *out)
{
    uint32_t index;if(!mp4_session_sample_index(f->session,track,&index))return false;
    /* A failed ordinary output retains a raw packet whose internal read has
     * advanced. That packet is still the next logical sample for this API. */
    if(f->pending[track]) {if(!index)return false;--index;}
    *out=index;return true;
}
static int prepare_unit(Mp4File *f,uint32_t selected,uint32_t index,Mp4PacketView packet,
                        Mp4CodecView codec,unsigned char record[52],void *unit,Mp4PreparedUnit *p)
{
    *p=(Mp4PreparedUnit){.packet=packet,.codec=codec,.payload=packet.sample.size,.avc=codec.kind==MP4_CODEC_AVC};
    const Mp4Movie *movie=mp4_session_movie(f->session);if(!movie)return -1;
    int64_t pts,dts,duration;
    if(!sample_times(packet.sample,movie->tracks[selected].timescale,&pts,&dts,&duration))return -1;
    if(p->avc) {
        if(mp4_avc_annexb(packet.data,packet.sample.size,codec.metadata.avc.nal_length_size,NULL,0,&p->payload)!=MP4_SAMPLE_OK)return -1;
        if((!index || !f->delivered[selected] || f->bootstrap[selected]) &&
           mp4_avc_parameter_prefix(codec.data,codec.size,NULL,0,&p->prefix)!=MP4_SAMPLE_OK)return -1;
    }
    if(p->prefix>MP4_UNIT_BYTES || p->payload>MP4_UNIT_BYTES-p->prefix)return -1;
    p->needed=(uint32_t)(p->prefix+p->payload);p->capacity=unit_word(record,4);
    p->data=(void *)(uintptr_t)unit_word(record,0);
    if(p->needed && (!p->data || p->capacity<p->needed)) {
        if(p->needed>MP4_UNIT_BYTES-64 || f->buffer_bytes>MP4_UNIT_BYTES-p->needed-64)return -1;
        Mp4UnitBuffer *buffer=calloc(1,sizeof(*buffer));if(!buffer)return -1;
        p->capacity=p->needed+64;p->data=guest_allocate(f,16,p->capacity);
        if(!p->data || (uintptr_t)p->data>UINT32_MAX || (uintptr_t)p->data%16) {
            if(p->data)guest_deallocate(f,p->data);
            free(buffer);return -1;
        }
        memset(p->data,0,p->capacity);buffer->data=p->data;p->buffer=buffer;
    }
    if(p->needed && (!guest_memory_range(p->data,p->needed,GUEST_MEMORY_WRITE) ||
        ranges_overlap(p->data,p->needed,unit,52) || ranges_overlap(p->data,p->needed,packet.data,packet.sample.size) ||
        ranges_overlap(p->data,p->needed,codec.data,codec.size))) {discard_unit(f,p);return -1;}
    unit_store(record,0,(uint32_t)(uintptr_t)p->data);unit_store(record,4,p->capacity);unit_store(record,8,p->needed);
    memcpy(record+0x10,&pts,8);memcpy(record+0x18,&dts,8);memcpy(record+0x20,&duration,8);
    unit_store(record,0x28,packet.sample.sync);unit_store(record,0x2c,selected);record[0x30]=p->avc;
    return 0;
}
static void publish_unit(Mp4File *f,uint32_t selected,Mp4PreparedUnit *p)
{
    /* Immutable packet/config bytes, lengths, conversions and disjoint output
     * ranges have all been validated. These deterministic stores cannot fail;
     * no guest callback occurs between positioning and these payload writes. */
    if(p->avc) {
        size_t written;
        if(p->prefix)(void)mp4_avc_parameter_prefix(p->codec.data,p->codec.size,p->data,p->prefix,&written);
        if(p->payload)(void)mp4_avc_annexb(p->packet.data,p->packet.sample.size,p->codec.metadata.avc.nal_length_size,
                          (unsigned char *)p->data+p->prefix,p->payload,&written);
    } else if(p->needed)memcpy(p->data,p->packet.data,p->needed);
    if(p->buffer) {
        p->buffer->next=f->buffers;f->buffers=p->buffer;p->buffer=NULL;f->buffer_bytes+=p->capacity;
    }
    ++f->delivered[selected];f->bootstrap[selected]=false;
}
static int next_unit(Mp4File *f,unsigned char record[52],void *unit)
{
    const Mp4Movie *movie=mp4_session_movie(f->session);if(!movie)return -1;
    uint32_t selected=MP4_MAX_TRACKS;Mp4Sample chosen={0};
    for(uint32_t i=0;i<movie->track_count;++i)if(f->enabled&(UINT32_C(1)<<i)) {
        Mp4Sample sample;Mp4SessionResult result;
        if(f->pending[i]) {
            Mp4PacketView view;if(!mp4_packet_view(f->pending[i],&view))return -1;
            sample=view.sample;result=MP4_SESSION_OK;
        } else result=mp4_session_peek(f->session,i,&sample);
        if(result==MP4_SESSION_END)continue;
        if(result!=MP4_SESSION_OK)return -1;
        if(selected==MP4_MAX_TRACKS || sample.offset<chosen.offset) {selected=i;chosen=sample;}
    }
    if(selected==MP4_MAX_TRACKS)return 1;
    uint32_t index;Mp4CodecView codec;
    if(!logical_index(f,selected,&index) || !codec_for(f,selected,chosen.description_index,&codec))return -1;
    if(!f->pending[selected] && mp4_session_read(f->session,selected,&f->pending[selected])!=MP4_SESSION_OK)return -1;
    Mp4PacketView packet;if(!mp4_packet_view(f->pending[selected],&packet))return -1;
    Mp4PreparedUnit prepared;
    if(prepare_unit(f,selected,index,packet,codec,record,unit,&prepared))return -1;
    publish_unit(f,selected,&prepared);mp4_packet_release(&f->pending[selected]);return 0;
}
static bool source_ticks(int64_t pts,uint32_t scale,int64_t *out)
{
    if(!scale || scale>INT32_MAX)return false;
    volatile float ratio=90000.0f/(float)scale;
    volatile double integer=(double)pts;volatile float rounded=(float)integer;
    volatile float converted=rounded/ratio;double checked=converted;
    if(!(checked>=-9223372036854775808.0 && checked<9223372036854775808.0))return false;
    *out=(int64_t)converted;return true;
}
static int reference_unit(Mp4File *f,unsigned char record[52],void *unit,bool forward)
{
    const Mp4Movie *movie=mp4_session_movie(f->session);if(!movie)return -1;
    uint32_t selected=MP4_MAX_TRACKS;
    for(uint32_t i=0;i<movie->track_count;++i)if(f->enabled&(UINT32_C(1)<<i)) {
        Mp4CodecView codec;
        if(!mp4_codec_config_view(f->codec[i],&codec))return -1;
        if(codec.kind==MP4_CODEC_AVC)selected=i;
    }
    if(selected==MP4_MAX_TRACKS)return -1;
    bool explicit_sync;uint32_t count,current,first,last,target;
    if(!mp4_session_has_sync_table(f->session,selected,&explicit_sync) ||
       !mp4_session_sample_count(f->session,selected,&count) || !logical_index(f,selected,&current))return -1;
    if(!explicit_sync)return 1;
    Mp4SessionResult result=mp4_session_find_sync(f->session,selected,0,MP4_SYNC_AT_OR_AFTER,&first);
    if(result!=MP4_SESSION_OK)return result==MP4_SESSION_END?1:-1;
    result=mp4_session_find_sync(f->session,selected,count,MP4_SYNC_BEFORE,&last);
    if(result!=MP4_SESSION_OK)return result==MP4_SESSION_END?1:-1;
    if(forward) {
        if(current<first)return 1;
        result=mp4_session_find_sync(f->session,selected,current,MP4_SYNC_AFTER,&target);
        if(result!=MP4_SESSION_OK)return result==MP4_SESSION_END?1:-1;
    } else if(current<=first || current>last)target=first;
    else {
        result=mp4_session_find_sync(f->session,selected,current,MP4_SYNC_BEFORE,&target);
        if(result!=MP4_SESSION_OK)return -1;
    }
    Mp4Packet *lease=NULL;Mp4PreparedUnit prepared={0};int status=-1;
    if(mp4_session_read_index(f->session,selected,target,&lease)!=MP4_SESSION_OK)return -1;
    Mp4PacketView packet;Mp4CodecView codec;
    if(!mp4_packet_view(lease,&packet) || !codec_for(f,selected,packet.sample.description_index,&codec) ||
       prepare_unit(f,selected,target,packet,codec,record,unit,&prepared))goto done;
    uint32_t indices[MP4_MAX_TRACKS],mask=UINT32_C(1)<<selected;indices[selected]=target;
    int64_t pts;memcpy(&pts,record+0x10,8);
    for(uint32_t i=0;i<movie->track_count;++i)if(i!=selected) {
        int64_t media;if(!source_ticks(pts,movie->tracks[i].timescale,&media))goto done;
        if(media<0)continue;
        result=mp4_session_index_dts(f->session,i,(uint64_t)media,&indices[i]);
        if(result==MP4_SESSION_END)continue;
        if(result!=MP4_SESSION_OK)goto done;
        mask|=UINT32_C(1)<<i;
    }
    if(mp4_session_reposition(f->session,mask,indices)!=MP4_SESSION_OK)goto done;
    publish_unit(f,selected,&prepared);
    for(uint32_t i=0;i<movie->track_count;++i)if(mask&(UINT32_C(1)<<i))mp4_packet_release(&f->pending[i]);
    unit_store(record,0x28,1);status=0;
done:
    discard_unit(f,&prepared);mp4_packet_release(&lease);return status;
}
static int get_reference(uint32_t handle,void *unit,bool forward)
{
    if(!guest_memory_range(unit,52,GUEST_MEMORY_READ|GUEST_MEMORY_WRITE))return -1;
    Mp4Slot *slot=begin_operation(handle);if(!slot)return -1;
    unsigned char record[52];memcpy(record,unit,sizeof(record));
    int result=reference_unit(slot->file,record,unit,forward);
    if(!result) {memcpy(unit,record,sizeof(record));slot->file->last_unit=unit;}
    trace_unit(slot->file,handle,forward?TRACE_REF2:TRACE_REF3,result,record);
    end_operation(slot);return result;
}
static bool private_time(Mp4SampleTime time,uint32_t scale,uint64_t *pts,uint64_t *dts)
{
    int64_t p,d,duration;
    Mp4Sample sample={.dts=time.dts,.pts=time.pts,.duration=time.duration};
    if(!sample_times(sample,scale,&p,&d,&duration))return false;
    *pts=(uint64_t)p;*dts=(uint64_t)d;return true;
}
static int jump_index(Mp4File *f,uint32_t track,bool video,uint64_t requested,uint32_t *out)
{
    const Mp4Movie *movie=mp4_session_movie(f->session);uint32_t count,runs;bool explicit_sync;
    if(!movie || !mp4_session_sample_count(f->session,track,&count) ||
       !mp4_session_timing_runs(f->session,track,&runs) || !mp4_session_has_sync_table(f->session,track,&explicit_sync))return -1;
    if(!count || (video && !explicit_sync))return -2;
    uint32_t scale=movie->tracks[track].timescale,index=0;
    Mp4TimeCursor cursor={0};Mp4SampleTime time;
    if(mp4_session_time_next(f->session,track,&cursor,&time)!=MP4_SESSION_OK)return -1;
    uint64_t previous,first_dts;
    if(!private_time(time,scale,&previous,&first_dts))return -1;
    if(!video && runs==1) {
        /* The provider's one-run audio path returns the following sample,
         * including index one at timestamp zero. It excludes the last interval. */
        int64_t delta;if(!packet_ticks(time.duration,scale,&delta))return -1;
        if(delta<=0 || requested/(uint64_t)delta>=count-1)return -2;
        *out=(uint32_t)(requested/(uint64_t)delta)+1;return 0;
    }
    bool found=false;uint64_t last_dts=first_dts;
    for(uint32_t i=1;i<count;++i) {
        if(mp4_session_time_next(f->session,track,&cursor,&time)!=MP4_SESSION_OK)return -1;
        uint64_t pts,dts;if(!private_time(time,scale,&pts,&dts))return -1;
        last_dts=dts;
        if(i==1 && requested<dts) {index=0;found=true;break;}
        if(previous<=requested && requested<pts) {index=i-1;found=true;break;}
        previous=pts;
    }
    if(!found) {
        /* Observed private bound mixes raw tkhd duration with twice the media
         * scale, using a signed 32-bit doubled value and two-word wrap. Keep
         * this compatibility rule separate from the exact ISO seek API. */
        uint32_t doubled=scale*UINT32_C(2);
        int64_t adjustment=doubled>=UINT32_C(0x80000000)?(int64_t)doubled-INT64_C(4294967296):doubled;
        uint64_t bound=movie->tracks[track].movie_duration+(uint64_t)adjustment;
        if(requested<last_dts || requested>bound)return -2;
        index=count-1;
    }
    if(explicit_sync) {
        uint32_t first,last;Mp4SessionResult result=mp4_session_find_sync(f->session,track,0,MP4_SYNC_AT_OR_AFTER,&first);
        if(result==MP4_SESSION_END) {if(video)return -2;}
        else {
            if(result!=MP4_SESSION_OK || mp4_session_find_sync(f->session,track,count,MP4_SYNC_BEFORE,&last)!=MP4_SESSION_OK)return -1;
            if(index && first!=last) {
                if(index<first || index>=last)index=last;
                else {
                    uint32_t before,after;
                    if(mp4_session_find_sync(f->session,track,index,MP4_SYNC_AT_OR_BEFORE,&before)!=MP4_SESSION_OK ||
                       mp4_session_find_sync(f->session,track,index,MP4_SYNC_AFTER,&after)!=MP4_SESSION_OK)return -1;
                    index=index-before<after-index?before:after;
                }
            }
        }
    }
    *out=index;return 0;
}
static int jump_pts(Mp4File *f,uint64_t requested)
{
    const Mp4Movie *movie=mp4_session_movie(f->session);if(!movie || !movie->track_count)return -1;
    uint32_t selected=MP4_MAX_TRACKS,indices[MP4_MAX_TRACKS],mask=0;bool video=false;
    for(uint32_t i=0;i<movie->track_count;++i) {
        if(!logical_index(f,i,&indices[i]))return -1;
        if(f->enabled&(UINT32_C(1)<<i)) {
            Mp4CodecView codec;if(!mp4_codec_config_view(f->codec[i],&codec))return -1;
            if(codec.kind==MP4_CODEC_AVC) {selected=i;video=true;}
        }
    }
    if(!video) {
        for(uint32_t i=0;i<movie->track_count;++i)if(f->enabled&(UINT32_C(1)<<i)) {
            uint32_t count;if(!mp4_session_sample_count(f->session,i,&count))return -1;
            if(indices[i]<count) {selected=i;break;}
        }
        if(selected==MP4_MAX_TRACKS)return -3;
    } else {
        uint32_t count;if(!mp4_session_sample_count(f->session,selected,&count))return -1;
        if(indices[selected]>=count)for(uint32_t i=0;i<movie->track_count;++i)if(f->enabled&(UINT32_C(1)<<i)) {
            indices[i]=0;mask|=UINT32_C(1)<<i;
        }
    }
    uint32_t target;int result=jump_index(f,selected,video,requested,&target);
    if(result) {
        /* The provider resets enabled streams when its selected video is at
         * EOF, even if selection then rejects the timestamp. Preserve that
         * observable -2 side effect. An on-demand metadata I/O failure still
         * leaves all old positions intact. */
        if(result==-2 && mask) {
            if(mp4_session_reposition(f->session,mask,indices)!=MP4_SESSION_OK)return -1;
            for(uint32_t i=0;i<movie->track_count;++i)if(mask&(UINT32_C(1)<<i))mp4_packet_release(&f->pending[i]);
        }
        return result;
    }
    if(!target) {
        mask=movie->track_count==32?UINT32_MAX:(UINT32_C(1)<<movie->track_count)-1;
        for(uint32_t i=0;i<movie->track_count;++i)indices[i]=0;
    } else {
        Mp4SampleTime time;uint64_t pts,dts;
        if(mp4_session_sample_time(f->session,selected,target,&time)!=MP4_SESSION_OK ||
           !private_time(time,movie->tracks[selected].timescale,&pts,&dts))return -1;
        for(uint32_t i=0;i<movie->track_count;++i)if(i!=selected) {
            bool equal=false;
            uint32_t count;if(!mp4_session_sample_count(f->session,i,&count))return -1;
            if(indices[i]<count) {
                uint64_t current_pts,current_dts;
                if(mp4_session_sample_time(f->session,i,indices[i],&time)!=MP4_SESSION_OK ||
                   !private_time(time,movie->tracks[i].timescale,&current_pts,&current_dts))return -1;
                equal=current_pts==pts;
            }
            if(equal)continue;
            int64_t signed_pts,media;memcpy(&signed_pts,&pts,sizeof(signed_pts));
            if(!source_ticks(signed_pts,movie->tracks[i].timescale,&media))return -1;
            if(media<0)continue;
            uint32_t index;Mp4SessionResult aligned=mp4_session_index_dts(f->session,i,(uint64_t)media,&index);
            if(aligned==MP4_SESSION_END)continue;
            if(aligned!=MP4_SESSION_OK)return -1;
            indices[i]=index;mask|=UINT32_C(1)<<i;
        }
        indices[selected]=target;mask|=UINT32_C(1)<<selected;
    }
    if(mp4_session_reposition(f->session,mask,indices)!=MP4_SESSION_OK)return -1;
    f->bootstrap[selected]=true;
    for(uint32_t i=0;i<movie->track_count;++i)if(mask&(UINT32_C(1)<<i))mp4_packet_release(&f->pending[i]);
    return 0;
}
EXPORT(SceMp4,0x96676BA0,int,sceMp4JumpPTS,uint32_t handle,uint64_t pts)
{
    Mp4Slot *slot=begin_operation(handle);if(!slot)return -1;
    int result=jump_pts(slot->file,pts);
    if(trace_file(slot->file,TRACE_JUMP,result))media_probe_record("MP4_JUMP_RESULT handle=0x%08" PRIx32 " pts=%" PRIu64 " result=%d",handle,pts,result);
    end_operation(slot);return result;
}
static int get_unit(uint32_t handle,void *unit)
{
    if(!guest_memory_range(unit,52,GUEST_MEMORY_READ|GUEST_MEMORY_WRITE))return -1;
    Mp4Slot *slot=begin_operation(handle);if(!slot)return -1;
    unsigned char record[52];memcpy(record,unit,sizeof(record));
    int result=next_unit(slot->file,record,unit);
    if(!result) {memcpy(unit,record,sizeof(record));slot->file->last_unit=unit;}
    trace_unit(slot->file,handle,TRACE_UNIT,result,record);
    end_operation(slot);return result;
}
/* Restore the caller's scope even when validation fails or a guest callback
 * reenters. Metadata reads outside unit requests do not consume the budget. */
static int timed_unit(unsigned op,uint32_t handle,void *unit)
{
#ifdef __SWITCH__
    bool previous=mp4_perf_unit;uint64_t start=media_perf_begin();mp4_perf_unit=true;
#endif
    int result=op?get_reference(handle,unit,op==1):get_unit(handle,unit);
#ifdef __SWITCH__
    uint64_t end=media_perf_tick(start);mp4_perf_unit=previous;unsigned call;
    if(media_perf_claim(&mp4_unit_perf,start,end,false,&call))
        media_perf_record("MP4_UNIT_PERF call=%u op=%u handle=%u result=%d total_us=%" PRIu64,
            call,op,handle,result,media_perf_us(start,end));
#endif
    return result;
}
EXPORT(SceMp4,0x32A15788,int,sceMp4GetNextUnit2Ref,uint32_t handle,void *unit)
{trace_unit_call(1,handle,unit,(uintptr_t)__builtin_return_address(0));return timed_unit(1,handle,unit);}
EXPORT(SceMp4,0x40C64DC0,int,sceMp4GetNextUnit3Ref,uint32_t handle,void *unit)
{trace_unit_call(2,handle,unit,(uintptr_t)__builtin_return_address(0));return timed_unit(2,handle,unit);}
EXPORT(SceMp4,0x20A01112,int,sceMp4GetNextUnit,uint32_t handle,void *unit)
{trace_unit_call(0,handle,unit,(uintptr_t)__builtin_return_address(0));return timed_unit(0,handle,unit);}
EXPORT(SceMp4,0xD092A066,int,sceMp4GetNextUnitData,uint32_t handle,void *destination)
{
    Mp4Slot *slot=begin_operation(handle);if(!slot)return -1;
    unsigned char record[12];int result=-1;uint32_t copied=0;
    if(guest_memory_range(slot->file->last_unit,sizeof(record),GUEST_MEMORY_READ)) {
        memcpy(record,slot->file->last_unit,sizeof(record));
        void *data=(void *)(uintptr_t)unit_word(record,0);uint32_t size=unit_word(record,8);
        if(data && size && guest_memory_range(data,size,GUEST_MEMORY_READ) &&
           guest_memory_range(destination,size,GUEST_MEMORY_WRITE)) {memmove(destination,data,size);copied=size;result=0;}
    }
    if(trace_file(slot->file,TRACE_DATA,result))media_probe_record("MP4_DATA_RESULT handle=0x%08" PRIx32 " result=%d bytes=%" PRIu32,handle,result,copied);
    end_operation(slot);return result;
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
