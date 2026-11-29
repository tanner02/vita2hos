#include <switch.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>
#include <inttypes.h>
#include "module.h"
#include "modules/SceVideodec.h"
#include "video_frame.h"
#include "media_probe.h"

_Static_assert(sizeof(SceAvcdecQueryDecoderInfo)==12,"decoder query ABI");
_Static_assert(sizeof(SceAvcdecInfo)==32,"picture info ABI");
#if UINTPTR_MAX==UINT32_MAX
_Static_assert(sizeof(SceAvcdecCtrl)==12,"decoder control ABI");
_Static_assert(sizeof(SceAvcdecAu)==24,"AU ABI");
_Static_assert(sizeof(SceAvcdecPicture)==100,"picture ABI");
_Static_assert(sizeof(SceAvcdecArrayPicture)==12,"picture array ABI");
#endif
#define AERR(name) ((int)SCE_AVCDEC_ERROR_##name)
#define VERR(name) ((int)SCE_VIDEODEC_ERROR_##name)
static Mutex video_guard;
static bool initialized;
static SceVideodecQueryInitInfoHwAvcdec library_config;
static uint32_t next_handle=1;
static struct {
    uint32_t handle;
    V2hAvc *backend;
    SceAvcdecBuf storage;
    uint32_t scratch_size;
    bool stopped;
} decoder;

static atomic_uint video_trace_count[9],video_trace_errors;
/* Counters are independent of decoder ownership and include validation exits.
 * The existing opt-in media recorder supplies the process-wide record bound. */
static int video_trace_result(unsigned op,int result,uintptr_t caller)
{
    unsigned count=atomic_fetch_add_explicit(&video_trace_count[op],1,memory_order_relaxed);
    bool first_error=result && !(atomic_fetch_or_explicit(&video_trace_errors,1u<<op,memory_order_relaxed)&(1u<<op));
    if(count<4 || first_error)media_probe_record("AVC_API_RESULT op=%u result=0x%08x caller=0x%08" PRIxPTR,op,(unsigned)result,caller);
    return result;
}
#define VIDEO_RETURN(op,value) return video_trace_result(op,(value),(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)))

static bool range(const void *p,uint64_t size)
{
    return p && size<=UINTPTR_MAX-(uintptr_t)p;
}
static bool overlaps(const void *a,uint64_t as,const void *b,uint64_t bs)
{
    return (uintptr_t)a<(uintptr_t)b+bs && (uintptr_t)b<(uintptr_t)a+as;
}
static int memory_size(const SceAvcdecQueryDecoderInfo *query,uint32_t *size)
{
    if(!query)return AERR(INVALID_POINTER);
    if(!query->horizontal || !query->vertical || query->horizontal>4096 || query->vertical>4096 ||
        (uint64_t)query->horizontal*query->vertical>(1u<<22))return AERR(UNSUPPORT_IMAGE_SIZE);
    if(!query->numOfRefFrames || query->numOfRefFrames>16)return AERR(INVALID_PARAM);
    uint64_t w=(query->horizontal+15)&~15u,h=(query->vertical+15)&~15u;
    uint64_t bytes=w*h*3/2*query->numOfRefFrames;
    if(bytes>UINT32_MAX)return AERR(OUT_OF_MEMORY);
    *size=(uint32_t)bytes; return 0;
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
static int lookup(const SceAvcdecCtrl *control)
{
    if(!control)return AERR(INVALID_POINTER);
    if(!initialized)return AERR(NOT_INITIALIZE);
    if(!decoder.handle || control->handle!=decoder.handle)return AERR(INVALID_STATE);
    if(control->frameBuf.pBuf!=decoder.storage.pBuf || control->frameBuf.size!=decoder.storage.size)return AERR(INVALID_PARAM);
    if(overlaps(control,sizeof(*control),decoder.storage.pBuf,decoder.storage.size))return AERR(INVALID_PARAM);
    return 0;
}
static int validate_pictures(const SceAvcdecArrayPicture *array)
{
    if(!array || !array->pPicture)return AERR(INVALID_POINTER);
    if(!array->numOfElm || array->numOfElm>16)return AERR(INVALID_PARAM);
    if(!range(array,sizeof(*array)) || !range(array->pPicture,array->numOfElm*sizeof(*array->pPicture)))return AERR(INVALID_POINTER);
    if(overlaps(array,sizeof(*array),decoder.storage.pBuf,decoder.storage.size) ||
        overlaps(array->pPicture,array->numOfElm*sizeof(*array->pPicture),decoder.storage.pBuf,decoder.storage.size))return AERR(INVALID_PARAM);
    for(uint32_t i=0;i<array->numOfElm;++i) {
        const SceAvcdecPicture *picture=array->pPicture[i];
        if(!picture)return AERR(INVALID_POINTER);
        if(!range(picture,sizeof(*picture)))return AERR(INVALID_POINTER);
        if(overlaps(picture,sizeof(*picture),decoder.storage.pBuf,decoder.storage.size))return AERR(INVALID_PARAM);
        if(picture->size!=sizeof(*picture))return AERR(INVALID_ARGUMENT_SIZE);
        const SceAvcdecFrame *frame=&picture->frame;
        if(frame->pPicture[1])return AERR(INVALID_PARAM); /* field-pair output not implemented */
        if(!frame->frameWidth || !frame->frameHeight || frame->frameWidth>4096 || frame->frameHeight>4096 || frame->framePitch<frame->frameWidth)return AERR(UNSUPPORT_IMAGE_SIZE);
        if(frame->pixelType<=2 && frame->opt.rgba.cscCoefficient>4)return AERR(INVALID_PARAM);
        uint32_t size; uint32_t result=v2h_video_output_size(frame->pixelType,frame->framePitch,frame->frameHeight,&size);
        if(result!=V2H_AVC_OK)return result==V2H_AVC_UNSUPPORTED?AERR(INVALID_COLOR_FORMAT):AERR(UNSUPPORT_IMAGE_SIZE);
        if(!range(frame->pPicture[0],size))return AERR(INVALID_POINTER);
        if(overlaps(frame->pPicture[0],size,decoder.storage.pBuf,decoder.storage.size) ||
            overlaps(frame->pPicture[0],size,array,sizeof(*array)) ||
            overlaps(frame->pPicture[0],size,array->pPicture,array->numOfElm*sizeof(*array->pPicture)))return AERR(INVALID_PARAM);
        for(uint32_t j=0;j<array->numOfElm;++j)
            if(overlaps(frame->pPicture[0],size,array->pPicture[j],sizeof(*picture)))return AERR(INVALID_PARAM);
    }
    return 0;
}
#ifdef VITA2HOS_HAS_AVC_DECODER
static int emit(SceAvcdecArrayPicture *array)
{
    uint32_t count=0;
    array->numOfOutput=0;
    while(count<array->numOfElm) {
        V2hAvcFrame info; uint32_t result=v2h_avc_frame(decoder.backend,&info);
        if(result==V2H_AVC_AGAIN || result==V2H_AVC_END)break;
        if(result!=V2H_AVC_OK)return backend_error(result);
        SceAvcdecPicture *picture=array->pPicture[count];
        if(info.width>picture->frame.frameWidth || info.height>picture->frame.frameHeight || info.size>decoder.scratch_size)return AERR(UNSUPPORT_IMAGE_SIZE);
        uint32_t capacity; result=v2h_video_output_size(picture->frame.pixelType,picture->frame.framePitch,picture->frame.frameHeight,&capacity);
        if(result!=V2H_AVC_OK)return backend_error(result);
        result=v2h_avc_copy(decoder.backend,decoder.storage.pBuf,decoder.scratch_size);
        if(result!=V2H_AVC_OK)return backend_error(result);
        V2hVideoOutput output={picture->frame.pixelType,picture->frame.framePitch,picture->frame.frameWidth,picture->frame.frameHeight,
            picture->frame.opt.rgba.alpha,picture->frame.opt.rgba.cscCoefficient,picture->frame.pPicture[0],capacity};
        result=v2h_video_frame(&info,decoder.storage.pBuf,info.size,&output);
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
{
    if(codec!=SCE_VIDEODEC_TYPE_HW_AVCDEC)VIDEO_RETURN(0,VERR(INVALID_TYPE));
    if(!config)VIDEO_RETURN(0,VERR(INVALID_POINTER));
    if(config->size!=sizeof(*config))VIDEO_RETURN(0,VERR(INVALID_ARGUMENT_SIZE));
    SceAvcdecQueryDecoderInfo query={config->horizontal,config->vertical,config->numOfRefFrames}; uint32_t bytes;
    int result=memory_size(&query,&bytes); if(result)VIDEO_RETURN(0,result+0x800); /* video-library error family */
    if(config->numOfStreams!=1)VIDEO_RETURN(0,VERR(INVALID_PARAM));
    mutexLock(&video_guard);
    if(initialized)result=VERR(ALREADY_USED);
#ifdef VITA2HOS_HAS_AVC_DECODER
    else { library_config=*config; initialized=true; result=0; }
#else
    else result=VERR(NOT_INITIALIZE);
#endif
    mutexUnlock(&video_guard); VIDEO_RETURN(0,result);
}
EXPORT(SceVideodecUser,0x3A5F4924,int,sceVideodecTermLibrary,SceVideodecType codec)
{
    if(codec!=SCE_VIDEODEC_TYPE_HW_AVCDEC)VIDEO_RETURN(1,VERR(INVALID_TYPE));
    mutexLock(&video_guard); int result=0;
    if(!initialized)result=VERR(NOT_INITIALIZE);
    else if(decoder.handle)result=VERR(INVALID_STATE);
    else { initialized=false; memset(&library_config,0,sizeof(library_config)); }
    mutexUnlock(&video_guard); VIDEO_RETURN(1,result);
}
EXPORT(SceVideodecUser,0x97E95EDB,int,sceAvcdecQueryDecoderMemSize,SceVideodecType codec,const SceAvcdecQueryDecoderInfo *query,SceAvcdecDecoderInfo *out)
{
    if(codec!=SCE_VIDEODEC_TYPE_HW_AVCDEC)VIDEO_RETURN(2,AERR(INVALID_TYPE));
    if(!out)VIDEO_RETURN(2,AERR(INVALID_POINTER));
    uint32_t bytes; int result=memory_size(query,&bytes);
    if(!result)out->frameMemSize=bytes;
    VIDEO_RETURN(2,result);
}
EXPORT(SceVideodecUser,0xE82BB69B,int,sceAvcdecCreateDecoder,SceVideodecType codec,SceAvcdecCtrl *control,const SceAvcdecQueryDecoderInfo *query)
{
    if(codec!=SCE_VIDEODEC_TYPE_HW_AVCDEC)VIDEO_RETURN(3,AERR(INVALID_TYPE));
    if(!control)VIDEO_RETURN(3,AERR(INVALID_POINTER));
    uint32_t size; int result=memory_size(query,&size); if(result)VIDEO_RETURN(3,result);
    if(!range(control->frameBuf.pBuf,control->frameBuf.size))VIDEO_RETURN(3,AERR(INVALID_POINTER));
    if(control->frameBuf.size<size)VIDEO_RETURN(3,AERR(OUT_OF_MEMORY));
    if(overlaps(control,sizeof(*control),control->frameBuf.pBuf,control->frameBuf.size) ||
        overlaps(query,sizeof(*query),control->frameBuf.pBuf,control->frameBuf.size))VIDEO_RETURN(3,AERR(INVALID_PARAM));
    mutexLock(&video_guard);
    if(!initialized)result=AERR(NOT_INITIALIZE);
    else if(decoder.handle)result=AERR(ALREADY_USED);
    else if(query->horizontal>library_config.horizontal || query->vertical>library_config.vertical || query->numOfRefFrames>library_config.numOfRefFrames)result=AERR(INVALID_PARAM);
    else if(next_handle>=INT32_MAX)result=AERR(OUT_OF_MEMORY);
#ifdef VITA2HOS_HAS_AVC_DECODER
    else {
        V2hAvc *backend=NULL; V2hAvcConfig config={query->horizontal,query->vertical,NULL,0};
        uint32_t status=v2h_avc_create(&config,&backend); result=backend_error(status);
        if(!result) { decoder.handle=next_handle++; decoder.backend=backend; decoder.storage=control->frameBuf; decoder.scratch_size=size/query->numOfRefFrames; decoder.stopped=false; control->handle=decoder.handle; }
    }
#endif
    mutexUnlock(&video_guard); VIDEO_RETURN(3,result);
}
EXPORT(SceVideodecUser,0x8A0E359E,int,sceAvcdecDeleteDecoder,SceAvcdecCtrl *control)
{
    mutexLock(&video_guard); int result=lookup(control);
    if(!result) {
#ifdef VITA2HOS_HAS_AVC_DECODER
        v2h_avc_destroy(decoder.backend);
#endif
        memset(&decoder,0,sizeof(decoder)); control->handle=0;
    }
    mutexUnlock(&video_guard); VIDEO_RETURN(4,result);
}
EXPORT(SceVideodecUser,0xD6190A06,int,sceAvcdecDecode,const SceAvcdecCtrl *control,const SceAvcdecAu *au,SceAvcdecArrayPicture *array)
{
    if(!au || !range(au->es.pBuf,au->es.size) || !au->es.size)VIDEO_RETURN(5,AERR(INVALID_POINTER));
    if(au->es.size>(16u<<20))VIDEO_RETURN(5,AERR(ES_BUFFER_FULL));
    mutexLock(&video_guard); int result=lookup(control);
    if(!result && overlaps(au,sizeof(*au),decoder.storage.pBuf,decoder.storage.size))result=AERR(INVALID_PARAM);
    if(!result)result=validate_pictures(array);
#ifdef VITA2HOS_HAS_AVC_DECODER
    if(!result) {
        if(decoder.stopped)result=AERR(INVALID_STATE);
        else { result=backend_error(v2h_avc_send(decoder.backend,au->es.pBuf,au->es.size,timestamp(au->pts),timestamp(au->dts))); if(!result)result=emit(array); }
    }
#endif
    mutexUnlock(&video_guard); VIDEO_RETURN(5,result);
}
EXPORT(SceVideodecUser,0x25F31020,int,sceAvcdecDecodeFlush,SceAvcdecCtrl *control)
{
    mutexLock(&video_guard); int result=lookup(control);
#ifdef VITA2HOS_HAS_AVC_DECODER
    if(!result) { result=backend_error(v2h_avc_reset(decoder.backend)); if(!result)decoder.stopped=false; }
#endif
    mutexUnlock(&video_guard); VIDEO_RETURN(6,result);
}
EXPORT(SceVideodecUser,0x9648D853,int,sceAvcdecDecodeStop,const SceAvcdecCtrl *control,SceAvcdecArrayPicture *array)
{
    mutexLock(&video_guard); int result=lookup(control);
    if(!result)result=validate_pictures(array);
#ifdef VITA2HOS_HAS_AVC_DECODER
    if(!result) {
        uint32_t status=v2h_avc_drain(decoder.backend);
        if(status==V2H_AVC_OK || status==V2H_AVC_END)decoder.stopped=true;
        if(status==V2H_AVC_AGAIN || status==V2H_AVC_OK || status==V2H_AVC_END)result=emit(array);
        else result=backend_error(status);
    }
#endif
    mutexUnlock(&video_guard); VIDEO_RETURN(7,result);
}
EXPORT(SceVideodecUser,0x441673E3,int,sceAvcdecDecodeAvailableSize,SceAvcdecCtrl *control)
{
    mutexLock(&video_guard); int result=lookup(control);
    if(!result)result=decoder.stopped?0:16u<<20;
    mutexUnlock(&video_guard); return result;
}
void SceVideodec_finish(void)
{
    mutexLock(&video_guard);
#ifdef VITA2HOS_HAS_AVC_DECODER
    if(decoder.backend)v2h_avc_destroy(decoder.backend);
#endif
    memset(&decoder,0,sizeof(decoder)); initialized=false; memset(&library_config,0,sizeof(library_config));
    mutexUnlock(&video_guard);
}
DECLARE_LIBRARY(SceVideodecUser,0x163C3727);
