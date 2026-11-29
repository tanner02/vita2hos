#include <switch.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <inttypes.h>
#include "module.h"
#include "modules/SceVideodec.h"
#include "modules/SceCodecEngine.h"
#include "modules/SceSysmem.h"
#include "guest_memory.h"
#include "video_frame.h"
#include "media_probe.h"
#ifdef __SWITCH__
#include "media_perf.h"
static MediaPerfBudget avc_perf;
static MediaPerfBudget avc_cadence;
#endif

_Static_assert(sizeof(SceAvcdecQueryDecoderInfo)==12,"decoder query ABI");
_Static_assert(sizeof(SceAvcdecInfo)==32,"picture info ABI");
#if UINTPTR_MAX==UINT32_MAX
_Static_assert(sizeof(SceAvcdecCtrl)==12,"decoder control ABI");
_Static_assert(sizeof(SceAvcdecAu)==24,"AU ABI");
_Static_assert(sizeof(SceAvcdecPicture)==100,"picture ABI");
_Static_assert(sizeof(SceAvcdecArrayPicture)==12,"picture array ABI");
_Static_assert(sizeof(SceVideodecMemoryInfo)==20,"library memory ABI");
_Static_assert(offsetof(SceVideodecMemoryInfo,pBuf)==12,"library memory pointer ABI");
#endif
#define AERR(name) ((int)SCE_AVCDEC_ERROR_##name)
#define VERR(name) ((int)SCE_VIDEODEC_ERROR_##name)
#define VIDEO_MAX_STREAMS 4U
typedef struct {
    SceCodecEngineLease codec;
    SceSysmemLease memory;
} VideoMemoryLease;
typedef struct {
    uint32_t handle;
    V2hAvc *backend;
    SceAvcdecBuf storage;
    uint32_t scratch_size;
    bool stopped;
    VideoMemoryLease lease;
#ifdef __SWITCH__
    uint64_t perf_started,perf_calls,perf_frames,perf_report,perf_send,perf_emit,perf_total,perf_errors;
#endif
} VideoDecoder;
static Mutex video_guard;
static bool initialized;
static SceVideodecQueryInitInfoHwAvcdec library_config;
static uint32_t next_handle=1;
static VideoDecoder decoders[VIDEO_MAX_STREAMS];
/* Only pixel bytes occupy caller workspace. Backend pointers and ownership
 * metadata stay private. All decoder operations serialize on video_guard, so
 * a library needs one maximum-sized YUV conversion workspace. */
static unsigned char *library_scratch;
static uint32_t library_scratch_size;
static bool library_owns_scratch;
static VideoMemoryLease library_lease;
static atomic_uint video_trace_count[11],video_trace_errors;
static int video_trace_result(unsigned op,int result,uintptr_t caller)
{
    unsigned count=atomic_load_explicit(&video_trace_count[op],memory_order_relaxed);
    while(count<4 && !atomic_compare_exchange_weak_explicit(&video_trace_count[op],&count,count+1,memory_order_relaxed,memory_order_relaxed)){}
    bool first_error=result && !(atomic_fetch_or_explicit(&video_trace_errors,1u<<op,memory_order_relaxed)&(1u<<op));
    if(count<4 || first_error)media_probe_record("AVC_API_RESULT op=%u result=0x%08x caller=0x%08" PRIxPTR,op,(unsigned)result,caller);
    return result;
}
#define VIDEO_RETURN(op,value) return video_trace_result(op,(value),(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)))
static bool range(const void *p,uint64_t size)
{return size<=SIZE_MAX && guest_memory_range(p,(size_t)size,GUEST_MEMORY_READ|GUEST_MEMORY_WRITE);}
static bool overlaps(const void *a,uint64_t as,const void *b,uint64_t bs)
{return (uintptr_t)a<(uintptr_t)b+bs && (uintptr_t)b<(uintptr_t)a+as;}
static bool video_release_memory(VideoMemoryLease *lease)
{
    if(lease->codec.owner)return SceCodecEngine_unpin_span(&lease->codec);
    if(lease->memory.block)return SceSysmem_release_span(&lease->memory);
    return true;
}

#ifdef VITA2HOS_HAS_AVC_DECODER
static bool video_acquire_memory(void *address,uint32_t size,VideoMemoryLease *lease)
{
    SceCodecSpanResult result=SceCodecEngine_pin_span(address,size,&lease->codec);
    if(result==CODEC_SPAN_INVALID)return false;
    if(result==CODEC_SPAN_NOT_OWNED)(void)SceSysmem_acquire_span(address,size,&lease->memory);
    if(range(address,size))return true;
    video_release_memory(lease);return false;
}

#endif
static int memory_size(const SceAvcdecQueryDecoderInfo *input,uint32_t *size)
{
    if(!guest_memory_range(input,sizeof(*input),GUEST_MEMORY_READ))return AERR(INVALID_POINTER);
    SceAvcdecQueryDecoderInfo query;memcpy(&query,input,sizeof(query));
    if(!query.numOfRefFrames)query.numOfRefFrames=1;
    if(!query.horizontal || !query.vertical || query.horizontal>4096 || query.vertical>4096 ||
        (uint64_t)query.horizontal*query.vertical>(1u<<22))return AERR(UNSUPPORT_IMAGE_SIZE);
    if(query.numOfRefFrames>16)return AERR(INVALID_PARAM);
    uint64_t w=(query.horizontal+15)&~15u,h=(query.vertical+15)&~15u;
    uint64_t bytes=w*h*3/2*query.numOfRefFrames;
    if(bytes>UINT32_MAX)return AERR(OUT_OF_MEMORY);
    *size=(uint32_t)bytes;return 0;
}
static int video_library_query(SceVideodecType codec,const SceVideodecQueryInitInfoHwAvcdec *input,
    SceVideodecQueryInitInfoHwAvcdec *config,uint32_t *workspace)
{
    if(codec!=SCE_VIDEODEC_TYPE_HW_AVCDEC)return VERR(INVALID_TYPE);
    if(!guest_memory_range(input,sizeof(*input),GUEST_MEMORY_READ))return VERR(INVALID_POINTER);
    memcpy(config,input,sizeof(*config));
    if(config->size!=sizeof(*config))return VERR(INVALID_ARGUMENT_SIZE);
    if(!config->numOfRefFrames)config->numOfRefFrames=1;
    if(!config->numOfStreams)config->numOfStreams=1;
    if(config->numOfStreams>VIDEO_MAX_STREAMS)return VERR(INVALID_PARAM);
    SceAvcdecQueryDecoderInfo query={config->horizontal,config->vertical,config->numOfRefFrames};uint32_t bytes;
    int result=memory_size(&query,&bytes);if(result)return result+0x800;
    query.numOfRefFrames=1;result=memory_size(&query,&bytes);
    if(result || bytes>UINT32_MAX-255)return VERR(OUT_OF_MEMORY);
    *workspace=(bytes+255)&~UINT32_C(255);return 0;
}
static int video_legacy_query(SceVideodecType codec,const SceVideodecQueryInitInfoHwAvcdec *input,
    SceVideodecQueryInitInfoHwAvcdec *config,uint32_t *workspace)
{
    int result=video_library_query(codec,input,config,workspace);
    if(result==VERR(INVALID_TYPE) || result==VERR(UNSUPPORT_IMAGE_SIZE))return VERR(INVALID_PARAM);
    if(result)return result;
    if(config->horizontal<64 || config->horizontal>1920 || config->vertical<64 || config->vertical>1088)return VERR(INVALID_PARAM);
    uint64_t pixels=(uint64_t)config->horizontal*config->vertical*3/2;
    uint32_t max_refs=(uint32_t)((12U<<20)/pixels);if(max_refs>16)max_refs=16;
    return config->numOfRefFrames>max_refs?VERR(INVALID_PARAM):0;
}
#ifdef VITA2HOS_HAS_AVC_DECODER
static int backend_error(uint32_t result)
{
    switch(result) {
    case V2H_AVC_OK:return 0;
    case V2H_AVC_AGAIN:return AERR(ES_BUFFER_FULL);
    case V2H_AVC_NOMEM:return AERR(OUT_OF_MEMORY);
    case V2H_AVC_LIMIT:return AERR(UNSUPPORT_IMAGE_SIZE);
    case V2H_AVC_UNSUPPORTED:return AERR(INVALID_COLOR_FORMAT);
    case V2H_AVC_STATE:return AERR(INVALID_STATE);
    default:return AERR(INVALID_STREAM);
    }
}
#endif
static int video_initialize(SceVideodecType codec,const SceVideodecQueryInitInfoHwAvcdec *input,void *provided,uint32_t available,bool legacy)
{
    SceVideodecQueryInitInfoHwAvcdec config;uint32_t required;
    int result=legacy?video_legacy_query(codec,input,&config,&required):video_library_query(codec,input,&config,&required);if(result)return result;
    if(provided && ((uintptr_t)provided&255))return VERR(INVALID_POINTER);
    if(provided && available<required)return VERR(OUT_OF_MEMORY);
    if(!provided && available)return VERR(INVALID_POINTER);
    mutexLock(&video_guard);
    if(initialized)result=VERR(ALREADY_USED);
#ifdef VITA2HOS_HAS_AVC_DECODER
    else {
        unsigned char *scratch=provided?provided:aligned_alloc(256,required);
        if(!scratch)result=VERR(OUT_OF_MEMORY);
        else if(provided && !video_acquire_memory(provided,available,&library_lease))result=VERR(INVALID_POINTER);
        else {
            library_scratch=scratch;library_scratch_size=required;library_owns_scratch=!provided;
            library_config=config;initialized=true;result=0;
        }
    }
#else
    else result=VERR(NOT_INITIALIZE);
#endif
    mutexUnlock(&video_guard);return result;
}
static bool video_release_library(void)
{
    if(!video_release_memory(&library_lease))return false;
    if(library_owns_scratch)free(library_scratch);
    library_scratch=NULL;library_scratch_size=0;library_owns_scratch=false;
    initialized=false;memset(&library_config,0,sizeof(library_config));return true;
}
static int lookup(const SceAvcdecCtrl *control,VideoDecoder **found)
{
    if(!guest_memory_range(control,sizeof(*control),GUEST_MEMORY_READ))return AERR(INVALID_POINTER);
    if(!initialized)return AERR(NOT_INITIALIZE);
    VideoDecoder *decoder=NULL;
    for(unsigned i=0;i<VIDEO_MAX_STREAMS;++i)if(decoders[i].handle && decoders[i].handle==control->handle){decoder=&decoders[i];break;}
    if(!decoder)return AERR(INVALID_STATE);
    if(control->frameBuf.pBuf!=decoder->storage.pBuf || control->frameBuf.size!=decoder->storage.size)return AERR(INVALID_PARAM);
    if(!range(decoder->storage.pBuf,decoder->storage.size) || !range(library_scratch,library_scratch_size))return AERR(INVALID_POINTER);
    if(overlaps(control,sizeof(*control),decoder->storage.pBuf,decoder->storage.size) ||
        overlaps(control,sizeof(*control),library_scratch,library_scratch_size))return AERR(INVALID_PARAM);
    *found=decoder;return 0;
}

static int validate_pictures(const SceAvcdecArrayPicture *array,const VideoDecoder *decoder)
{
    if(!range(array,sizeof(*array)))return AERR(INVALID_POINTER);
    if(!array->pPicture)return AERR(INVALID_POINTER);
    if(!array->numOfElm || array->numOfElm>16)return AERR(INVALID_PARAM);
    if(!guest_memory_range(array->pPicture,array->numOfElm*sizeof(*array->pPicture),GUEST_MEMORY_READ))return AERR(INVALID_POINTER);
    if(overlaps(array,sizeof(*array),decoder->storage.pBuf,decoder->storage.size) ||
        overlaps(array->pPicture,array->numOfElm*sizeof(*array->pPicture),decoder->storage.pBuf,decoder->storage.size))return AERR(INVALID_PARAM);
    if(overlaps(array,sizeof(*array),library_scratch,library_scratch_size) ||
        overlaps(array->pPicture,array->numOfElm*sizeof(*array->pPicture),library_scratch,library_scratch_size))return AERR(INVALID_PARAM);
    for(uint32_t i=0;i<array->numOfElm;++i) {
        const SceAvcdecPicture *picture=array->pPicture[i];
        if(!picture)return AERR(INVALID_POINTER);
        if(!range(picture,sizeof(*picture)))return AERR(INVALID_POINTER);
        if(overlaps(picture,sizeof(*picture),decoder->storage.pBuf,decoder->storage.size))return AERR(INVALID_PARAM);
        if(overlaps(picture,sizeof(*picture),library_scratch,library_scratch_size))return AERR(INVALID_PARAM);
        if(picture->size!=sizeof(*picture))return AERR(INVALID_ARGUMENT_SIZE);
        const SceAvcdecFrame *frame=&picture->frame;
        if(frame->pPicture[1])return AERR(INVALID_PARAM); /* field-pair output not implemented */
        if(!frame->frameWidth || !frame->frameHeight || frame->frameWidth>4096 || frame->frameHeight>4096 || frame->framePitch<frame->frameWidth)return AERR(UNSUPPORT_IMAGE_SIZE);
        if(frame->pixelType<=2 && frame->opt.rgba.cscCoefficient>4)return AERR(INVALID_PARAM);
        uint32_t size; uint32_t result=v2h_video_output_size(frame->pixelType,frame->framePitch,frame->frameHeight,&size);
        if(result!=V2H_AVC_OK)return result==V2H_AVC_UNSUPPORTED?AERR(INVALID_COLOR_FORMAT):AERR(UNSUPPORT_IMAGE_SIZE);
        if(!range(frame->pPicture[0],size))return AERR(INVALID_POINTER);
        if(overlaps(frame->pPicture[0],size,decoder->storage.pBuf,decoder->storage.size) ||
            overlaps(frame->pPicture[0],size,array,sizeof(*array)) ||
            overlaps(frame->pPicture[0],size,array->pPicture,array->numOfElm*sizeof(*array->pPicture)))return AERR(INVALID_PARAM);
        if(overlaps(frame->pPicture[0],size,library_scratch,library_scratch_size))return AERR(INVALID_PARAM);
        for(uint32_t j=0;j<array->numOfElm;++j)
            if(overlaps(frame->pPicture[0],size,array->pPicture[j],sizeof(*picture)))return AERR(INVALID_PARAM);
    }
    return 0;
}
#ifdef VITA2HOS_HAS_AVC_DECODER
static int emit(SceAvcdecArrayPicture *array,VideoDecoder *decoder)
{
    uint32_t count=0;
    array->numOfOutput=0;
    while(count<array->numOfElm) {
        V2hAvcFrame info; uint32_t result=v2h_avc_frame(decoder->backend,&info);
        if(result==V2H_AVC_AGAIN || result==V2H_AVC_END)break;
        if(result!=V2H_AVC_OK)return backend_error(result);
        SceAvcdecPicture *picture=array->pPicture[count];
        if(info.width>picture->frame.frameWidth || info.height>picture->frame.frameHeight || info.size>decoder->scratch_size || info.size>library_scratch_size)return AERR(UNSUPPORT_IMAGE_SIZE);
        uint32_t capacity; result=v2h_video_output_size(picture->frame.pixelType,picture->frame.framePitch,picture->frame.frameHeight,&capacity);
        if(result!=V2H_AVC_OK)return backend_error(result);
        result=v2h_avc_copy(decoder->backend,library_scratch,decoder->scratch_size);
        if(result!=V2H_AVC_OK)return backend_error(result);
        V2hVideoOutput output={picture->frame.pixelType,picture->frame.framePitch,picture->frame.frameWidth,picture->frame.frameHeight,
            picture->frame.opt.rgba.alpha,picture->frame.opt.rgba.cscCoefficient,picture->frame.pPicture[0],capacity};
        result=v2h_video_frame(&info,library_scratch,info.size,&output);
        if(result!=V2H_AVC_OK)return backend_error(result);
        SceAvcdecInfo metadata={0};
        uint64_t pts=info.pts==V2H_AVC_NO_TIMESTAMP?UINT64_MAX:(uint64_t)info.pts;
        metadata.pts.upper=(uint32_t)(pts>>32); metadata.pts.lower=(uint32_t)pts;
        metadata.colourPrimaries=(uint8_t)info.primaries; metadata.transferCharacteristics=(uint8_t)info.transfer;
        metadata.matrixCoefficients=(uint8_t)info.matrix; metadata.videoFullRangeFlag=(uint8_t)info.full_range;
        picture->info=metadata; picture->frame.horizontalSize=info.width; picture->frame.verticalSize=info.height;
        picture->frame.frameCropLeftOffset=picture->frame.frameCropRightOffset=picture->frame.frameCropTopOffset=picture->frame.frameCropBottomOffset=0;
        if(atomic_fetch_add_explicit(&video_trace_count[8],1,memory_order_relaxed)<4)
            media_probe_record("AVC_FRAME width=%u height=%u format=0x%x pts=%" PRIu64,info.width,info.height,picture->frame.pixelType,pts);
        ++count;
        array->numOfOutput=count;
    }
    array->numOfOutput=count; return 0;
}
static int64_t timestamp(SceVideodecTimeStamp t)
{
    uint64_t value=(uint64_t)t.upper<<32|t.lower;
    if(value==UINT64_MAX)return V2H_AVC_NO_TIMESTAMP;
    /* Signed transport preserves every non-sentinel timestamp bit. */
    int64_t signed_value; memcpy(&signed_value,&value,sizeof(value)); return signed_value;
}
#endif

EXPORT(SceVideodecUser,0xF1AF65A3,int,sceVideodecInitLibrary,SceVideodecType codec,const SceVideodecQueryInitInfoHwAvcdec *config)
{VIDEO_RETURN(0,video_initialize(codec,config,NULL,0,false));}
EXPORT(SceVideodecUser,0x6731BB2D,int,sceVideodecQueryMemSize,SceVideodecType codec,const SceVideodecQueryInitInfo *query,uint32_t *out)
{
    if(!range(out,sizeof(*out)))VIDEO_RETURN(9,VERR(INVALID_POINTER));
    SceVideodecQueryInitInfoHwAvcdec config;uint32_t size;
    int result=video_legacy_query(codec,(const void *)query,&config,&size);
    if(!result) {
        mutexLock(&video_guard);
        if(initialized)result=VERR(ALREADY_USED);
#ifdef VITA2HOS_HAS_AVC_DECODER
        else memcpy(out,&size,sizeof(size));
#else
        else result=VERR(NOT_INITIALIZE);
#endif
        mutexUnlock(&video_guard);
    }
    VIDEO_RETURN(9,result);
}
EXPORT(SceVideodecUser,0x230A78FF,int,sceVideodecInitLibraryWithUnmapMem,SceVideodecType codec,SceVideodecMemoryInfo *memory,const SceVideodecQueryInitInfo *query)
{
    if(!range(memory,sizeof(*memory)))VIDEO_RETURN(10,VERR(INVALID_POINTER));
    SceVideodecMemoryInfo copy;memcpy(&copy,memory,sizeof(copy));
    VIDEO_RETURN(10,video_initialize(codec,(const void *)query,copy.pBuf,copy.size,true));
}
EXPORT(SceVideodecUser,0x3A5F4924,int,sceVideodecTermLibrary,SceVideodecType codec)
{
    if(codec!=SCE_VIDEODEC_TYPE_HW_AVCDEC)VIDEO_RETURN(1,VERR(INVALID_TYPE));
    mutexLock(&video_guard);int result=0;
    if(!initialized)result=VERR(NOT_INITIALIZE);
    else {
        for(unsigned i=0;i<VIDEO_MAX_STREAMS;++i)if(decoders[i].handle){result=VERR(INVALID_STATE);break;}
        if(!result && !video_release_library())result=VERR(INVALID_STATE);
    }
    mutexUnlock(&video_guard);VIDEO_RETURN(1,result);
}
EXPORT(SceVideodecUser,0x97E95EDB,int,sceAvcdecQueryDecoderMemSize,SceVideodecType codec,const SceAvcdecQueryDecoderInfo *query,SceAvcdecDecoderInfo *out)
{
    if(codec!=SCE_VIDEODEC_TYPE_HW_AVCDEC)VIDEO_RETURN(2,AERR(INVALID_TYPE));
    if(!range(out,sizeof(*out)))VIDEO_RETURN(2,AERR(INVALID_POINTER));
    uint32_t bytes;int result=memory_size(query,&bytes);
    if(!result)out->frameMemSize=bytes;
    VIDEO_RETURN(2,result);
}
EXPORT(SceVideodecUser,0xE82BB69B,int,sceAvcdecCreateDecoder,SceVideodecType codec,SceAvcdecCtrl *control,const SceAvcdecQueryDecoderInfo *input)
{
    if(codec!=SCE_VIDEODEC_TYPE_HW_AVCDEC)VIDEO_RETURN(3,AERR(INVALID_TYPE));
    if(!range(control,sizeof(*control)))VIDEO_RETURN(3,AERR(INVALID_POINTER));
    uint32_t size;int result=memory_size(input,&size);if(result)VIDEO_RETURN(3,result);
    SceAvcdecQueryDecoderInfo query=*input;if(!query.numOfRefFrames)query.numOfRefFrames=1;
    SceAvcdecBuf storage=control->frameBuf;
    if(!range(storage.pBuf,storage.size))VIDEO_RETURN(3,AERR(INVALID_POINTER));
    if(storage.size<size)VIDEO_RETURN(3,AERR(OUT_OF_MEMORY));
    if(overlaps(control,sizeof(*control),storage.pBuf,storage.size) ||
        overlaps(input,sizeof(*input),storage.pBuf,storage.size))VIDEO_RETURN(3,AERR(INVALID_PARAM));
    mutexLock(&video_guard);VideoDecoder *decoder=NULL;
    if(!initialized)result=AERR(NOT_INITIALIZE);
    else if(query.horizontal>library_config.horizontal || query.vertical>library_config.vertical || query.numOfRefFrames>library_config.numOfRefFrames)result=AERR(INVALID_PARAM);
    else if(next_handle>=INT32_MAX)result=AERR(OUT_OF_MEMORY);
    else {
        for(unsigned i=0;i<library_config.numOfStreams;++i) {
            if(!decoders[i].handle){if(!decoder)decoder=&decoders[i];continue;}
            if(control->handle==decoders[i].handle || overlaps(storage.pBuf,storage.size,decoders[i].storage.pBuf,decoders[i].storage.size) ||
                overlaps(control,sizeof(*control),decoders[i].storage.pBuf,decoders[i].storage.size)){result=AERR(INVALID_PARAM);break;}
        }
        if(!result && !decoder)result=AERR(ALREADY_USED);
        if(!result && (overlaps(storage.pBuf,storage.size,library_scratch,library_scratch_size) ||
            overlaps(control,sizeof(*control),library_scratch,library_scratch_size)))result=AERR(INVALID_PARAM);
        if(!result) {
#ifdef VITA2HOS_HAS_AVC_DECODER
            VideoMemoryLease held={0};
            if(!video_acquire_memory(storage.pBuf,storage.size,&held))result=AERR(INVALID_POINTER);
            else {
                V2hAvc *backend=NULL;V2hAvcConfig config={query.horizontal,query.vertical,NULL,0};
                result=backend_error(v2h_avc_create(&config,&backend));
                if(!result) {
                    *decoder=(VideoDecoder){.handle=next_handle++,.backend=backend,.storage=storage,.scratch_size=size/query.numOfRefFrames,.lease=held};
                    held=(VideoMemoryLease){0};control->handle=decoder->handle;
                } else video_release_memory(&held);
            }
#else
            result=AERR(NOT_INITIALIZE);
#endif
        }
    }
    mutexUnlock(&video_guard);VIDEO_RETURN(3,result);
}
EXPORT(SceVideodecUser,0x8A0E359E,int,sceAvcdecDeleteDecoder,SceAvcdecCtrl *control)
{
    if(!range(control,sizeof(*control)))VIDEO_RETURN(4,AERR(INVALID_POINTER));
    mutexLock(&video_guard);VideoDecoder *decoder=NULL;int result=lookup(control,&decoder);
    if(!result && !video_release_memory(&decoder->lease))result=AERR(INVALID_STATE);
    if(!result) {
#ifdef VITA2HOS_HAS_AVC_DECODER
        v2h_avc_destroy(decoder->backend);
#endif
        memset(decoder,0,sizeof(*decoder));control->handle=0;
    }
    mutexUnlock(&video_guard);VIDEO_RETURN(4,result);
}
EXPORT(SceVideodecUser,0xD6190A06,int,sceAvcdecDecode,const SceAvcdecCtrl *control,const SceAvcdecAu *au,SceAvcdecArrayPicture *array)
{
    if(!guest_memory_range(au,sizeof(*au),GUEST_MEMORY_READ))VIDEO_RETURN(5,AERR(INVALID_POINTER));
    SceAvcdecAu copy=*au;
    if(!copy.es.size || !guest_memory_range(copy.es.pBuf,copy.es.size,GUEST_MEMORY_READ))VIDEO_RETURN(5,AERR(INVALID_POINTER));
    if(copy.es.size>(16u<<20))VIDEO_RETURN(5,AERR(ES_BUFFER_FULL));
#ifdef __SWITCH__
    uint64_t t0=media_perf_begin();
#endif
    mutexLock(&video_guard);VideoDecoder *decoder=NULL;int result=lookup(control,&decoder);
#ifdef __SWITCH__
    uint64_t t1=media_perf_tick(t0);
#endif
    if(!result && (overlaps(au,sizeof(*au),decoder->storage.pBuf,decoder->storage.size) ||
        overlaps(au,sizeof(*au),library_scratch,library_scratch_size) ||
        overlaps(copy.es.pBuf,copy.es.size,library_scratch,library_scratch_size)))result=AERR(INVALID_PARAM);
    if(!result)result=validate_pictures(array,decoder);
#ifdef __SWITCH__
    uint64_t t2=media_perf_tick(t0),t3=t2;
#endif
#ifdef VITA2HOS_HAS_AVC_DECODER
    if(!result) {
        if(decoder->stopped)result=AERR(INVALID_STATE);
        else {
            result=backend_error(v2h_avc_send(decoder->backend,copy.es.pBuf,copy.es.size,timestamp(copy.pts),timestamp(copy.dts)));
#ifdef __SWITCH__
            t3=media_perf_tick(t0);
#endif
            if(!result)result=emit(array,decoder);
        }
    }
#endif
#ifdef __SWITCH__
    uint64_t t4=media_perf_tick(t0),calls=0,frames=0,elapsed=0,send_total=0,emit_total=0,total=0,errors=0;
    uint32_t handle=0,output=0;bool force=false,cadence=false;unsigned cadence_call=0;
    if(t0 && decoder) {
        if(!decoder->perf_started)decoder->perf_started=t0;
        ++decoder->perf_calls;output=result?0:array->numOfOutput;decoder->perf_frames+=output;
        handle=decoder->handle;calls=decoder->perf_calls;frames=decoder->perf_frames;elapsed=media_perf_us(decoder->perf_started,t4);
        decoder->perf_send+=media_perf_us(t2,t3);decoder->perf_emit+=media_perf_us(t3,t4);decoder->perf_total+=media_perf_us(t0,t4);
        send_total=decoder->perf_send;emit_total=decoder->perf_emit;total=decoder->perf_total;
        if(result)++decoder->perf_errors;
        errors=decoder->perf_errors;
        if(calls>=32 && !(calls&(calls-1)))cadence=media_perf_claim(&avc_cadence,t0,t4,true,&cadence_call);
        force=media_perf_us(decoder->perf_report?decoder->perf_report:t0,t4)>=1000000;
    }
    unsigned call;bool record=media_perf_claim(&avc_perf,t0,t4,force,&call);
    if(record && decoder)decoder->perf_report=t4;
#endif
    mutexUnlock(&video_guard);
#ifdef __SWITCH__
    if(cadence)media_perf_record("AVC_CADENCE sample=%u handle=%u calls=%" PRIu64 " frames=%" PRIu64 " errors=%" PRIu64 " elapsed_us=%" PRIu64
        " send_total_us=%" PRIu64 " emit_total_us=%" PRIu64 " decode_total_us=%" PRIu64,
        cadence_call,handle,calls,frames,errors,elapsed,send_total,emit_total,total);
    if(record)media_perf_record("AVC_PERF call=%u handle=%u calls=%" PRIu64 " bytes=%u output=%u frames=%" PRIu64 " elapsed_us=%" PRIu64
        " wait_validate_us=%" PRIu64 " pictures_us=%" PRIu64 " send_us=%" PRIu64 " emit_us=%" PRIu64 " total_us=%" PRIu64 " result=0x%08x",
        call,handle,calls,copy.es.size,output,frames,elapsed,media_perf_us(t0,t1),media_perf_us(t1,t2),media_perf_us(t2,t3),media_perf_us(t3,t4),media_perf_us(t0,t4),(unsigned)result);
#endif
    VIDEO_RETURN(5,result);
}
EXPORT(SceVideodecUser,0x25F31020,int,sceAvcdecDecodeFlush,SceAvcdecCtrl *control)
{
    mutexLock(&video_guard);VideoDecoder *decoder=NULL;int result=lookup(control,&decoder);
#ifdef VITA2HOS_HAS_AVC_DECODER
    if(!result){result=backend_error(v2h_avc_reset(decoder->backend));if(!result)decoder->stopped=false;}
#endif
    mutexUnlock(&video_guard);VIDEO_RETURN(6,result);
}
EXPORT(SceVideodecUser,0x9648D853,int,sceAvcdecDecodeStop,const SceAvcdecCtrl *control,SceAvcdecArrayPicture *array)
{
    mutexLock(&video_guard);VideoDecoder *decoder=NULL;int result=lookup(control,&decoder);
    if(!result)result=validate_pictures(array,decoder);
#ifdef VITA2HOS_HAS_AVC_DECODER
    if(!result) {
        uint32_t status=v2h_avc_drain(decoder->backend);
        if(status==V2H_AVC_OK || status==V2H_AVC_END)decoder->stopped=true;
        if(status==V2H_AVC_AGAIN || status==V2H_AVC_OK || status==V2H_AVC_END)result=emit(array,decoder);
        else result=backend_error(status);
    }
#endif
    mutexUnlock(&video_guard);VIDEO_RETURN(7,result);
}
EXPORT(SceVideodecUser,0x441673E3,int,sceAvcdecDecodeAvailableSize,SceAvcdecCtrl *control)
{
    mutexLock(&video_guard);VideoDecoder *decoder=NULL;int result=lookup(control,&decoder);
    if(!result)result=decoder->stopped?0:16u<<20;
    mutexUnlock(&video_guard);return result;
}
void SceVideodec_finish(void)
{
    mutexLock(&video_guard);
    for(unsigned i=0;i<VIDEO_MAX_STREAMS;++i) {
        VideoDecoder *decoder=&decoders[i];
#ifdef VITA2HOS_HAS_AVC_DECODER
        if(decoder->backend){v2h_avc_destroy(decoder->backend);decoder->backend=NULL;}
#endif
        if(video_release_memory(&decoder->lease))memset(decoder,0,sizeof(*decoder));
    }
    (void)video_release_library();mutexUnlock(&video_guard);
}
DECLARE_LIBRARY(SceVideodecUser,0x163C3727);
