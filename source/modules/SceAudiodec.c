#include <switch.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <stdatomic.h>
#include <inttypes.h>
#include "module.h"
#include "log.h"
#include "modules/SceAudiodec.h"
#include "libatrac9.h"
#include "structures.h"
#include "media_probe.h"
#include "guest_memory.h"
#include "modules/SceCodecEngine.h"
#include "modules/SceSysmem.h"
#include "aac_decoder.h"

static atomic_uint audio_trace_counts[4],audio_trace_errors;
static int audio_trace_result(unsigned op,uint32_t codec,int result,uintptr_t caller)
{
    if(!media_probe_active())return result;
    unsigned count=atomic_load_explicit(&audio_trace_counts[op],memory_order_relaxed);
    while(count<4 && !atomic_compare_exchange_weak_explicit(&audio_trace_counts[op],&count,count+1,memory_order_relaxed,memory_order_relaxed)){}
    bool first_error=result<0 && !(atomic_fetch_or_explicit(&audio_trace_errors,1u<<op,memory_order_relaxed)&(1u<<op));
    if(count<4 || first_error)media_probe_record("AUDIODEC_API_RESULT op=%u codec=0x%08x result=0x%08x caller=0x%08" PRIxPTR,
        op,(unsigned)codec,(unsigned)result,caller);
    return result;
}
#define AUDIO_RETURN(op,codec,value) return audio_trace_result(op,codec,(value),(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)))

/* Public transport comes from the pinned SDK; backend metadata stays private. */
_Static_assert(sizeof(SceAudiodecInfo) == 28, "Audiodec info ABI");
#if UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(SceAudiodecCtrl) == 40, "Audiodec control ABI");
#endif
/* LibAtrac9's bit reader has no size argument. Copy the admitted <=1KiB input
 * into owned zero-padded lookahead storage, then reject consumption beyond the
 * supplied superframe remainder before publishing PCM. Padding does not
 * replace the backend's internal array/index validation. */
enum { AUDIO_ES_SCRATCH = 8192+8, AUDIO_MAX_PCM_SAMPLES = 256*2 };
typedef struct {
    Atrac9Handle backend;
    unsigned char es[AUDIO_ES_SCRATCH];
    short pcm[AUDIO_MAX_PCM_SAMPLES];
} AudioContext;
typedef struct {unsigned char es[1792];int16_t pcm[2048];} AacWorkspace;
typedef struct {SceCodecEngineLease codec;SceSysmemLease memory;} AudioMemoryLease;
typedef struct {bool ready;uint32_t limit,used;} AudioLibrary;
typedef struct AudioDecoder {
    int32_t handle, internal_error;
    uint32_t codec,budget;
    AudioLibrary *owner;
    bool external, failed;
    SceUIntVAddr external_va;
    AudioContext *context;
    Atrac9CodecInfo info;
    uint32_t superframe_left, frame_index;
    unsigned char config[4];
    V2hAacConfig aac_config;
    V2hAac *aac;
    AacWorkspace *aac_workspace;
    AudioMemoryLease lease;
    struct AudioDecoder *next;
} AudioDecoder;
static Mutex audio_lock;
static AudioDecoder *audio_decoders;
static AudioLibrary audio_libraries[2];
/* Firmware process initialization prepares independent external records, with
 * 16 AT9 channels and 8 AAC streams, before ordinary InitLibrary is called. */
static AudioLibrary audio_external[2]={{true,SCE_AUDIODEC_AT9_MAX_CH_IN_LIBRARY,0},{true,SCE_AUDIODEC_AAC_MAX_STREAMS,0}};
static uint64_t audio_next_handle = 1;
static unsigned audio_failure_logs;

static uint32_t context_bytes(void)
{ return ((uint32_t)sizeof(AudioContext)+255U)&~255U; }
static uint32_t context_bytes_for(uint32_t codec)
{return codec==SCE_AUDIODEC_TYPE_AAC?((uint32_t)sizeof(AacWorkspace)+255U)&~255U:context_bytes();}
static unsigned audio_index(uint32_t codec){return codec==SCE_AUDIODEC_TYPE_AAC;}
static void *audio_workspace(const AudioDecoder *d)
{return d->codec==SCE_AUDIODEC_TYPE_AAC?(void *)d->aac_workspace:(void *)d->context;}
static bool audio_any_ready(void)
{return audio_libraries[0].ready || audio_libraries[1].ready || audio_decoders;}
static bool audio_writable(const void *p,size_t bytes)
{return guest_memory_range(p,bytes,GUEST_MEMORY_READ|GUEST_MEMORY_WRITE);}
static int codec_supported(uint32_t codec)
{
    if (codec == SCE_AUDIODEC_TYPE_AT9) return 0;
#ifdef VITA2HOS_HAS_AAC_DECODER
    if (codec == SCE_AUDIODEC_TYPE_AAC) return 0;
#endif
    if (codec >= SCE_AUDIODEC_TYPE_MP3 && codec <= SCE_AUDIODEC_TYPE_CELP)
        return (int)SCE_AUDIODEC_ERROR_UNSUPPORTED;
    return (int)SCE_AUDIODEC_ERROR_INVALID_TYPE;
}
static int valid_ctrl(const SceAudiodecCtrl *ctrl)
{
    if ((uintptr_t)ctrl%_Alignof(SceAudiodecCtrl) || !guest_memory_range(ctrl,sizeof(*ctrl),GUEST_MEMORY_READ))
        return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    return ctrl->size == sizeof(*ctrl) ? 0 : (int)SCE_AUDIODEC_ERROR_INVALID_SIZE;
}
/* Validate indexes BEFORE the backend uses ChannelConfigs[index] (six entries).
 * This provider admits only mono, dual mono and stereo (indexes0..2). */
static int config_input(const SceAudiodecCtrl *ctrl, unsigned char config[4])
{
    int result = valid_ctrl(ctrl);
    if (result) return result;
    if (ctrl->wordLength != SCE_AUDIODEC_WORD_LENGTH_16BITS)
        return (int)SCE_AUDIODEC_ERROR_INVALID_WORD_LENGTH;
    if ((uintptr_t)ctrl->pInfo%4 || !guest_memory_range(ctrl->pInfo,sizeof(SceAudiodecInfoAt9),GUEST_MEMORY_READ))
        return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    if (ctrl->pInfo->size != sizeof(SceAudiodecInfoAt9))
        return (int)SCE_AUDIODEC_ERROR_INVALID_SIZE;
    memcpy(config, ctrl->pInfo->at9.configData, 4);
    uint32_t frame_bytes = (((uint32_t)config[2]<<3) | (config[3]>>5))+1;
    uint32_t frames = 1U << ((config[3]>>3)&3);
    if (config[0] != 0xfe || (config[1]&1) || ((config[1]>>1)&7)>2 ||
        frame_bytes*frames > SCE_AUDIODEC_AT9_MAX_ES_SIZE)
        return (int)SCE_AUDIODEC_AT9_ERROR_INVALID_CONFIG;
    return 0;
}
static AudioDecoder *find_decoder(int32_t handle)
{
    if (handle > 0) for (AudioDecoder *d = audio_decoders; d; d = d->next)
        if (d->handle == handle) return d;
    return NULL;
}
static bool span(const void *p, size_t bytes)
{ return guest_memory_range(p,bytes,GUEST_MEMORY_READ); }
static bool overlap(const void *a, size_t a_size, const void *b, size_t b_size)
{
    uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x <= y ? y-x < a_size : x-y < b_size;
}
/* audio_lock protects the list and every workspace while these run. */
static bool audio_overlaps_workspace(const void *p,size_t bytes)
{
    for(AudioDecoder *d=audio_decoders;d;d=d->next)
        if(overlap(p,bytes,audio_workspace(d),context_bytes_for(d->codec)))return true;
    return false;
}
static bool audio_output_control(SceAudiodecCtrl *ctrl)
{return audio_writable(ctrl,sizeof(*ctrl)) && !audio_overlaps_workspace(ctrl,sizeof(*ctrl));}
static bool audio_release_memory(AudioMemoryLease *lease)
{
    if(lease->codec.owner)return SceCodecEngine_unpin_span(&lease->codec);
    if(lease->memory.block)return SceSysmem_release_span(&lease->memory);
    return true;
}
static bool audio_acquire_memory(void *p,uint32_t size,AudioMemoryLease *lease)
{
    SceCodecSpanResult result=SceCodecEngine_pin_span(p,size,&lease->codec);
    if(result==CODEC_SPAN_INVALID)return false;
    if(result==CODEC_SPAN_NOT_OWNED)(void)SceSysmem_acquire_span(p,size,&lease->memory);
    if(audio_writable(p,size))return true;
    (void)audio_release_memory(lease);return false;
}
#ifdef VITA2HOS_HAS_AAC_DECODER
static int aac_status(uint32_t status)
{
    switch(status) {
    case V2H_AAC_OK:return 0;
    case V2H_AAC_NOMEM:return (int)SCE_AUDIODEC_ERROR_OUT_OF_MEMORY;
    case V2H_AAC_UNSUPPORTED:return (int)SCE_AUDIODEC_ERROR_UNSUPPORTED;
    case V2H_AAC_INVALID:return (int)SCE_AUDIODEC_ERROR_INVALID_INIT_PARAM;
    case V2H_AAC_LIMIT:return (int)SCE_AUDIODEC_ERROR_INVALID_SIZE;
    default:return (int)SCE_AUDIODEC_ERROR_API_FAIL;
    }
}
static int aac_config_input(const SceAudiodecCtrl *ctrl,V2hAacConfig *out)
{
    int result=valid_ctrl(ctrl);if(result)return result;
    if(ctrl->wordLength!=16)return (int)SCE_AUDIODEC_ERROR_INVALID_WORD_LENGTH;
    if((uintptr_t)ctrl->pInfo%4 || !span(ctrl->pInfo,4))return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    uint32_t size;memcpy(&size,ctrl->pInfo,4);
    if(size!=16 && size!=20)return (int)SCE_AUDIODEC_ERROR_INVALID_SIZE;
    if(!span(ctrl->pInfo,size))return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    SceAudiodecInfoAac info={0};memcpy(&info,ctrl->pInfo,size);
    if(info.ch<1 || info.ch>2)return (int)SCE_AUDIODEC_AAC_ERROR_INVALID_CH;
    V2hAacConfig config={info.samplingRate,info.ch,info.isAdts,info.isSbr};
    result=aac_status(v2h_aac_validate(&config));if(!result)*out=config;
    return result;
}
#endif
static void backend_failure(AudioDecoder *d, int error)
{
    d->internal_error = error;
    d->failed = true;
    if (audio_failure_logs < 64) {
        ++audio_failure_logs;
        LOG("AUDIODEC_FAIL handle=%d codec=0x%x internal=0x%08x", d->handle,(unsigned)d->codec,(unsigned)error);
    }
}
static int initialize_backend(AudioDecoder *d)
{
#ifdef VITA2HOS_HAS_AAC_DECODER
    if(d->codec==SCE_AUDIODEC_TYPE_AAC) {
        uint32_t status=d->aac?v2h_aac_reset(d->aac):v2h_aac_create(&d->aac_config,&d->aac);
        int result=aac_status(status);if(result)return result;
        memset(d->aac_workspace,0,sizeof(*d->aac_workspace));d->failed=false;d->internal_error=0;return 0;
    }
#endif
    memset(d->context, 0, sizeof(*d->context));
    int error = Atrac9InitDecoder(&d->context->backend, d->config);
    if (!error) error = Atrac9GetCodecInfo(&d->context->backend, &d->info);
    if (error) { d->internal_error = error; d->failed = true; return (int)SCE_AUDIODEC_AT9_ERROR_INVALID_CONFIG; }
    const Atrac9CodecInfo *i = &d->info;
    if (i->channels < 1 || i->channels > 2 || i->frameSamples < 1 || i->frameSamples > 256 ||
        i->framesInSuperframe < 1 || i->framesInSuperframe > 8 || i->superframeSize < 1 ||
        i->superframeSize > SCE_AUDIODEC_AT9_MAX_ES_SIZE || i->samplingRate <= 0 || i->wlength != 16)
        return (int)SCE_AUDIODEC_AT9_ERROR_INVALID_CONFIG;
    d->superframe_left = (uint32_t)i->superframeSize;
    d->frame_index = 0;
    d->internal_error = 0;
    d->failed = false;
    return 0;
}
static bool release_decoder_storage(AudioDecoder *d)
{
    if(!audio_release_memory(&d->lease))return false;
    if(d->codec==SCE_AUDIODEC_TYPE_AAC) {
#ifdef VITA2HOS_HAS_AAC_DECODER
        v2h_aac_destroy(d->aac);d->aac=NULL;
#endif
        if(!d->external)free(d->aac_workspace);
    } else if(!d->external)free(d->context);
    return true;
}
static bool destroy_decoder(AudioDecoder *d)
{
    if(!release_decoder_storage(d))return false;
    AudioDecoder **link = &audio_decoders;
    while (*link != d) link = &(*link)->next;
    *link = d->next;
    d->owner->used-=d->budget;
    free(d);
    return true;
}
void SceAudiodec_finish(void)
{
    mutexLock(&audio_lock);
    while (audio_decoders)if(!destroy_decoder(audio_decoders))break;
    if(!audio_decoders) {
        memset(audio_libraries,0,sizeof(audio_libraries));
        audio_external[0]=(AudioLibrary){true,SCE_AUDIODEC_AT9_MAX_CH_IN_LIBRARY,0};
        audio_external[1]=(AudioLibrary){true,SCE_AUDIODEC_AAC_MAX_STREAMS,0};
    }
    mutexUnlock(&audio_lock);
}

EXPORT(SceAudiodecUser,0x445C2CEF,int,sceAudiodecInitLibrary,uint32_t codec, SceAudiodecInitParam *params)
{
    int result = codec_supported(codec);
    if (result) AUDIO_RETURN(0,codec,result);
    if ((uintptr_t)params%4 || !span(params,sizeof(*params))) AUDIO_RETURN(0,codec,(int)SCE_AUDIODEC_ERROR_INVALID_PTR);
    SceAudiodecInitParam copy;memcpy(&copy,params,sizeof(copy));
    uint32_t limit=codec==SCE_AUDIODEC_TYPE_AT9?copy.at9.totalCh:copy.aac.totalStreams;
    uint32_t maximum=codec==SCE_AUDIODEC_TYPE_AT9?SCE_AUDIODEC_AT9_MAX_CH_IN_LIBRARY:SCE_AUDIODEC_AAC_MAX_STREAMS;
    if (copy.size != sizeof(copy) || !limit || limit>maximum)
        AUDIO_RETURN(0,codec,(int)SCE_AUDIODEC_ERROR_INVALID_INIT_PARAM);
    mutexLock(&audio_lock);
    AudioLibrary *library=&audio_libraries[audio_index(codec)];
    result = library->ready ? (int)SCE_AUDIODEC_ERROR_ALREADY_INITIALIZED : 0;
    if (!result)*library=(AudioLibrary){true,limit,0};
    mutexUnlock(&audio_lock);
    AUDIO_RETURN(0,codec,result);
}
EXPORT(SceAudiodecUser,0x45719B9D,int,sceAudiodecTermLibrary,uint32_t codec)
{
    int result = codec_supported(codec);
    if (result) return result;
    mutexLock(&audio_lock);
    AudioLibrary *library=&audio_libraries[audio_index(codec)];
    result = !library->ready ? (int)SCE_AUDIODEC_ERROR_NOT_INITIALIZED :
        library->used ? (int)SCE_AUDIODEC_ERROR_A_HANDLE_IN_USE : 0;
    if (!result)memset(library,0,sizeof(*library));
    mutexUnlock(&audio_lock);
    return result;
}
EXPORT(SceAudiodecUser,0xDB712ABC,int,sceAudiodecGetContextSize,SceAudiodecCtrl *ctrl, uint32_t codec)
{
    int result = codec_supported(codec);
#ifdef VITA2HOS_HAS_AAC_DECODER
    if(!result && codec==SCE_AUDIODEC_TYPE_AAC) {
        V2hAacConfig config;result=aac_config_input(ctrl,&config);
        AUDIO_RETURN(1,codec,result?result:(int)context_bytes_for(codec));
    }
#endif
    unsigned char config[4];
    if (!result) result = config_input(ctrl, config);
    AUDIO_RETURN(1,codec,result ? result : (int)context_bytes());
}
static int create_decoder(SceAudiodecCtrl *ctrl, uint32_t codec, SceUIntVAddr va, uint32_t bytes, bool external)
{
    int result = codec_supported(codec);
    unsigned char config[4]={0};V2hAacConfig aac_config={0};
    if (!result) {
#ifdef VITA2HOS_HAS_AAC_DECODER
        if(codec==SCE_AUDIODEC_TYPE_AAC)result=aac_config_input(ctrl,&aac_config);
        else
#endif
        result=config_input(ctrl,config);
    }
    if (result) return result;
    uint32_t needed=context_bytes_for(codec);void *context=(void *)(uintptr_t)va;
    uint32_t info_bytes=codec==SCE_AUDIODEC_TYPE_AAC?ctrl->pInfo->size:(uint32_t)sizeof(SceAudiodecInfoAt9);
    if(!audio_writable(ctrl,sizeof(*ctrl)) ||
       (codec==SCE_AUDIODEC_TYPE_AT9 && !audio_writable(ctrl->pInfo,info_bytes)))return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    if(external && (!va || (va&255U)))return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    if (external && (bytes < needed || (uint64_t)va+bytes > UINT64_C(0x100000000)))
        return (int)SCE_AUDIODEC_ERROR_INVALID_SIZE;
    if(external && (overlap(context,needed,ctrl,sizeof(*ctrl)) || overlap(context,needed,ctrl->pInfo,info_bytes)))
        return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    mutexLock(&audio_lock);
    AudioLibrary *library=external?&audio_external[audio_index(codec)]:&audio_libraries[audio_index(codec)];
    uint32_t budget=codec==SCE_AUDIODEC_TYPE_AAC?1:((config[1]>>1)&7)==0?1:2;
    if(!audio_output_control(ctrl) || audio_overlaps_workspace(ctrl->pInfo,info_bytes))result=(int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    else if (!library->ready) result = (int)SCE_AUDIODEC_ERROR_NOT_INITIALIZED;
    else if (ctrl->handle) result = find_decoder(ctrl->handle) ?
        (int)SCE_AUDIODEC_ERROR_A_HANDLE_IN_USE : (int)SCE_AUDIODEC_ERROR_INVALID_HANDLE;
    else if (audio_next_handle > INT32_MAX) result = (int)SCE_AUDIODEC_ERROR_ALL_HANDLES_IN_USE;
    else {
        if(budget>library->limit-library->used)result=codec==SCE_AUDIODEC_TYPE_AT9?
            (int)SCE_AUDIODEC_ERROR_CH_SHORTAGE:(int)SCE_AUDIODEC_ERROR_ALL_HANDLES_IN_USE;
    }
    if (!result && external) {
        if(audio_overlaps_workspace(context,needed))result=(int)SCE_AUDIODEC_ERROR_A_HANDLE_IN_USE;
    }
    AudioDecoder *d = NULL;
    if (!result) {
        d = calloc(1, sizeof(*d));
        if (!d) result = (int)SCE_AUDIODEC_ERROR_OUT_OF_MEMORY;
        else {
            d->external = external;
            d->external_va = va;
            d->codec=codec;d->owner=library;d->budget=budget;d->aac_config=aac_config;
            void *workspace=external?context:aligned_alloc(256,needed);
            if(codec==SCE_AUDIODEC_TYPE_AAC)d->aac_workspace=workspace;else d->context=workspace;
            if(!workspace)result=(int)SCE_AUDIODEC_ERROR_OUT_OF_MEMORY;
            else if(overlap(workspace,needed,ctrl,sizeof(*ctrl)) || overlap(workspace,needed,ctrl->pInfo,info_bytes))
                result=(int)SCE_AUDIODEC_ERROR_INVALID_SIZE;
            else if(external && !audio_acquire_memory(workspace,needed,&d->lease))result=(int)SCE_AUDIODEC_ERROR_INVALID_PTR;
            else {memcpy(d->config,config,4);result=initialize_backend(d);}
        }
    }
    if (!result) {
        d->handle = (int32_t)audio_next_handle++;
        d->next = audio_decoders;
        audio_decoders = d;
        library->used+=budget;
        if(codec==SCE_AUDIODEC_TYPE_AT9) {
            SceAudiodecInfoAt9 info=ctrl->pInfo->at9;
            info.ch=(uint32_t)d->info.channels;info.samplingRate=(uint32_t)d->info.samplingRate;
            info.superFrameSize=(uint32_t)d->info.superframeSize;info.framesInSuperFrame=(uint32_t)d->info.framesInSuperframe;
            info.bitRate=(uint32_t)((uint64_t)d->info.superframeSize*8*(uint32_t)d->info.samplingRate /
                ((uint32_t)d->info.frameSamples*(uint32_t)d->info.framesInSuperframe));
            ctrl->pInfo->at9=info;
            ctrl->maxEsSize=(uint32_t)d->info.superframeSize;
            ctrl->maxPcmSize=(uint32_t)d->info.frameSamples*info.ch*sizeof(short);
        } else {
            ctrl->maxEsSize=d->aac_config.is_adts?1792:1536;
            ctrl->maxPcmSize=1024*d->aac_config.channels*2;
        }
        ctrl->handle = d->handle;
        ctrl->inputEsSize = ctrl->outputPcmSize = 0;
    } else if (d) {
        (void)release_decoder_storage(d);
        free(d);
    }
    mutexUnlock(&audio_lock);
    return result;
}
EXPORT(SceAudiodecUser,0x4DFD3AAA,int,sceAudiodecCreateDecoder,SceAudiodecCtrl *ctrl, uint32_t codec)
{ AUDIO_RETURN(2,codec,create_decoder(ctrl, codec, 0, 0, false)); }
EXPORT(SceAudiodecUser,0x56085DFB,int,sceAudiodecCreateDecoderExternal,SceAudiodecCtrl *ctrl,
       uint32_t codec, SceUIntVAddr context, uint32_t bytes)
{ AUDIO_RETURN(3,codec,create_decoder(ctrl, codec, context, bytes, true)); }
static int delete_decoder(SceAudiodecCtrl *ctrl, SceUIntVAddr *va, bool external)
{
    int result = valid_ctrl(ctrl);
    if (result) return result;
    if (external && ((uintptr_t)va%4 || !audio_writable(va,sizeof(*va))))return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    mutexLock(&audio_lock);
    AudioDecoder *d = find_decoder(ctrl->handle);
    result=!audio_output_control(ctrl)?(int)SCE_AUDIODEC_ERROR_INVALID_PTR:
        !d?(audio_any_ready()?(int)SCE_AUDIODEC_ERROR_INVALID_HANDLE:(int)SCE_AUDIODEC_ERROR_NOT_INITIALIZED):
        d->external!=external?(int)SCE_AUDIODEC_ERROR_INVALID_HANDLE:0;
    if(!result && external && (audio_overlaps_workspace(va,sizeof(*va)) || overlap(va,sizeof(*va),ctrl,sizeof(*ctrl))))
        result=(int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    if (!result) {
        SceUIntVAddr original = d->external_va;
        if(!destroy_decoder(d))result=(int)SCE_AUDIODEC_ERROR_BUSY;
        else {
            ctrl->handle = 0;
            ctrl->inputEsSize = ctrl->outputPcmSize = 0;
            if (external) *va = original;
        }
    }
    mutexUnlock(&audio_lock);
    return result;
}
EXPORT(SceAudiodecUser,0xE7A24E16,int,sceAudiodecDeleteDecoder,SceAudiodecCtrl *ctrl)
{ return delete_decoder(ctrl, NULL, false); }
EXPORT(SceAudiodecUser,0xE4EA05BB,int,sceAudiodecDeleteDecoderExternal,SceAudiodecCtrl *ctrl, SceUIntVAddr *va)
{ return delete_decoder(ctrl, va, true); }

#ifdef VITA2HOS_HAS_AAC_DECODER
static unsigned aac_frame_traces;
static int decode_aac_locked(AudioDecoder *d,SceAudiodecCtrl *ctrl,uint32_t frames)
{
    SceAudiodecCtrl copy=*ctrl;ctrl->inputEsSize=ctrl->outputPcmSize=0;
    if(frames!=1)return (int)SCE_AUDIODEC_ERROR_INVALID_NFRAMES;
    if(copy.wordLength!=16)return (int)SCE_AUDIODEC_ERROR_INVALID_WORD_LENGTH;
    uint32_t maximum=d->aac_config.is_adts?1792:1536,expected=1024*d->aac_config.channels*2;
    if(!copy.maxEsSize || copy.maxEsSize>maximum || copy.maxPcmSize<expected || copy.maxPcmSize>expected*2)
        return (int)SCE_AUDIODEC_ERROR_INVALID_SIZE;
    if(!span(copy.pEs,copy.maxEsSize) || !audio_writable(copy.pPcm,copy.maxPcmSize) ||
       overlap(copy.pEs,copy.maxEsSize,copy.pPcm,copy.maxPcmSize) ||
       overlap(copy.pEs,copy.maxEsSize,ctrl,sizeof(*ctrl)) || overlap(copy.pPcm,copy.maxPcmSize,ctrl,sizeof(*ctrl)) ||
       audio_overlaps_workspace(copy.pEs,copy.maxEsSize) || audio_overlaps_workspace(copy.pPcm,copy.maxPcmSize))
        return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    if(d->failed)return (int)SCE_AUDIODEC_ERROR_API_FAIL;
    memcpy(d->aac_workspace->es,copy.pEs,copy.maxEsSize);
    V2hAacFrame frame={0};int32_t error=0;
    uint32_t status=v2h_aac_decode(d->aac,d->aac_workspace->es,copy.maxEsSize,d->aac_workspace->pcm,2048,&frame,&error);
    int result=aac_status(status);
    if(result) {backend_failure(d,error?error:result);return result;}
    uint32_t pcm_bytes=frame.samples*frame.channels*2;
    if(!frame.consumed || frame.consumed>copy.maxEsSize || pcm_bytes>copy.maxPcmSize) {
        backend_failure(d,(int)SCE_AUDIODEC_ERROR_INVALID_SIZE);return (int)SCE_AUDIODEC_ERROR_API_FAIL;
    }
    memcpy(copy.pPcm,d->aac_workspace->pcm,pcm_bytes);
    ctrl->inputEsSize=frame.consumed;ctrl->outputPcmSize=pcm_bytes;d->internal_error=0;
    if(media_probe_active() && aac_frame_traces<4) {
        ++aac_frame_traces;
        media_probe_record("AAC_FRAME handle=%d bytes=%u samples=%u channels=%u rate=%u",d->handle,
            frame.consumed,frame.samples,frame.channels,frame.sample_rate);
    }
    return 0;
}
#endif
static int decode_frames(SceAudiodecCtrl *ctrl, uint32_t frames)
{
    int result = valid_ctrl(ctrl);
    if (result) return result;
    mutexLock(&audio_lock);
    AudioDecoder *d = find_decoder(ctrl->handle);
    if(!audio_output_control(ctrl))result=(int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    else if(!d)result=audio_any_ready()?(int)SCE_AUDIODEC_ERROR_INVALID_HANDLE:(int)SCE_AUDIODEC_ERROR_NOT_INITIALIZED;
    else if(!audio_writable(audio_workspace(d),context_bytes_for(d->codec)))result=(int)SCE_AUDIODEC_ERROR_INVALID_PTR;
#ifdef VITA2HOS_HAS_AAC_DECODER
    else if(d->codec==SCE_AUDIODEC_TYPE_AAC)result=decode_aac_locked(d,ctrl,frames);
#endif
    else {
        ctrl->inputEsSize = ctrl->outputPcmSize = 0;
        uint32_t pcm_bytes = (uint32_t)d->info.frameSamples*(uint32_t)d->info.channels*sizeof(short);
        if (!frames || frames > SCE_AUDIODEC_AT9_MAX_NFRAMES) result = (int)SCE_AUDIODEC_ERROR_INVALID_NFRAMES;
        else if (ctrl->wordLength != 16) result = (int)SCE_AUDIODEC_ERROR_INVALID_WORD_LENGTH;
        else if (ctrl->maxEsSize < (uint32_t)d->info.superframeSize || ctrl->maxEsSize > SCE_AUDIODEC_AT9_MAX_ES_SIZE ||
            ctrl->maxPcmSize < pcm_bytes || ctrl->maxPcmSize > 256U*2*sizeof(short))
            result = (int)SCE_AUDIODEC_ERROR_INVALID_SIZE;
        else {
            size_t es_capacity = (size_t)ctrl->maxEsSize*frames, pcm_capacity = (size_t)ctrl->maxPcmSize*frames;
            if (!span(ctrl->pEs, es_capacity) || !audio_writable(ctrl->pPcm, pcm_capacity) ||
                overlap(ctrl->pEs, es_capacity, ctrl->pPcm, pcm_capacity) ||
                audio_overlaps_workspace(ctrl->pEs,es_capacity) ||
                audio_overlaps_workspace(ctrl->pPcm,pcm_capacity) ||
                overlap(ctrl->pEs, es_capacity, ctrl, sizeof(*ctrl)) ||
                overlap(ctrl->pPcm, pcm_capacity, ctrl, sizeof(*ctrl)))
                result = (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
        }
        if (!result && d->failed) result = (int)SCE_AUDIODEC_ERROR_API_FAIL;
        for (uint32_t i = 0; !result && i < frames; ++i) {
            memset(d->context->es, 0, sizeof(d->context->es));
            memcpy(d->context->es, ctrl->pEs+ctrl->inputEsSize, d->superframe_left);
            int used = 0;
            int error = Atrac9Decode(&d->context->backend, d->context->es, d->context->pcm, &used);
            if (error || used <= 0 || (uint32_t)used > d->superframe_left) {
                backend_failure(d, error ? error : (int)SCE_AUDIODEC_ERROR_INVALID_SIZE);
                result = (int)SCE_AUDIODEC_ERROR_API_FAIL;
                break;
            }
            d->superframe_left -= (uint32_t)used;
            uint32_t consumed = (uint32_t)used;
            if (++d->frame_index == (uint32_t)d->info.framesInSuperframe) {
                consumed += d->superframe_left; /* superframe padding */
                d->superframe_left = (uint32_t)d->info.superframeSize;
                d->frame_index = 0;
            } else if (!d->superframe_left) {
                backend_failure(d, (int)SCE_AUDIODEC_ERROR_INVALID_SIZE);
                result = (int)SCE_AUDIODEC_ERROR_API_FAIL;
                break;
            }
            memcpy((unsigned char *)ctrl->pPcm+ctrl->outputPcmSize, d->context->pcm, pcm_bytes);
            ctrl->inputEsSize += consumed;
            ctrl->outputPcmSize += pcm_bytes;
            d->internal_error = 0;
        }
    }
    mutexUnlock(&audio_lock);
    return result;
}
EXPORT(SceAudiodecUser,0xCCDABA04,int,sceAudiodecDecode,SceAudiodecCtrl *ctrl)
{ return decode_frames(ctrl, 1); }
EXPORT(SceAudiodecUser,0x8018AA9B,int,sceAudiodecDecodeNFrames,SceAudiodecCtrl *ctrl, uint32_t frames)
{ return decode_frames(ctrl, frames); }
EXPORT(SceAudiodecUser,0xF72F9B64,int,sceAudiodecClearContext,SceAudiodecCtrl *ctrl)
{
    int result = valid_ctrl(ctrl);
    if (result) return result;
    mutexLock(&audio_lock);
    AudioDecoder *d = find_decoder(ctrl->handle);
    result=!audio_output_control(ctrl)?(int)SCE_AUDIODEC_ERROR_INVALID_PTR:
        !d?(audio_any_ready()?(int)SCE_AUDIODEC_ERROR_INVALID_HANDLE:(int)SCE_AUDIODEC_ERROR_NOT_INITIALIZED):
        !audio_writable(audio_workspace(d),context_bytes_for(d->codec))?(int)SCE_AUDIODEC_ERROR_INVALID_PTR:initialize_backend(d);
    if (!result) ctrl->inputEsSize = ctrl->outputPcmSize = 0;
    mutexUnlock(&audio_lock);
    return result;
}
EXPORT(SceAudiodecUser,0x883B0CF5,int,sceAudiodecGetInternalError,SceAudiodecCtrl *ctrl, int32_t *error)
{
    int result = valid_ctrl(ctrl);
    if (result) return result;
    if((uintptr_t)error%4 || !audio_writable(error,sizeof(*error)))return (int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    mutexLock(&audio_lock);
    AudioDecoder *d = find_decoder(ctrl->handle);
    result=!d?(audio_any_ready()?(int)SCE_AUDIODEC_ERROR_INVALID_HANDLE:(int)SCE_AUDIODEC_ERROR_NOT_INITIALIZED):0;
    if(!result && (audio_overlaps_workspace(error,sizeof(*error)) || overlap(error,sizeof(*error),ctrl,sizeof(*ctrl))))
        result=(int)SCE_AUDIODEC_ERROR_INVALID_PTR;
    if (!result) *error = d->internal_error;
    mutexUnlock(&audio_lock);
    return result;
}
DECLARE_LIBRARY(SceAudiodecUser,0x2AA62046);
