#include "aac_decoder.h"
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/codec_internal.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>

_Static_assert(sizeof(enum AVCodecID)==4,"Compile AAC bridge with -fno-short-enums");
/* Shared with the AVC bridge: serialize FFmpeg setup, tables and decoding. */
void v2h_avc_backend_lock(void);
void v2h_avc_backend_unlock(void);
struct V2hAac {
    AVCodecContext *codec;
    AVFrame *frame;
    AVPacket *packet;
    const FFCodec *implementation;
    V2hAacConfig config;
};
static const uint32_t sample_rates[]={96000,88200,64000,48000,44100,32000,24000,22050,16000,12000,11025,8000,7350};
static uint32_t validate(const V2hAacConfig *config,unsigned *index)
{
    if(!config || !config->channels || config->channels>2 || config->is_adts>1 || config->is_sbr>1)return V2H_AAC_INVALID;
    if(config->is_sbr)return V2H_AAC_UNSUPPORTED;
    unsigned rate=0;while(rate<sizeof(sample_rates)/sizeof(sample_rates[0]) && sample_rates[rate]!=config->sample_rate)++rate;
    if(rate==sizeof(sample_rates)/sizeof(sample_rates[0]))return V2H_AAC_INVALID;
    if(index)*index=rate;
    return V2H_AAC_OK;
}
uint32_t v2h_aac_validate(const V2hAacConfig *config)
{return validate(config,NULL);}
static uint32_t error_status(int error)
{return error==AVERROR(ENOMEM)?V2H_AAC_NOMEM:V2H_AAC_BAD_STREAM;}
static void release(V2hAac *d)
{av_packet_free(&d->packet);av_frame_free(&d->frame);avcodec_free_context(&d->codec);free(d);}
uint32_t v2h_aac_create(const V2hAacConfig *config,V2hAac **out)
{
    if(!out)return V2H_AAC_INVALID;
    /* HE-AAC needs separate configuration and output-rate validation. Keep
     * it explicit until an owned SBR fixture establishes those semantics. */
    unsigned rate;uint32_t checked=validate(config,&rate);if(checked)return checked;
    v2h_avc_backend_lock();uint32_t result=V2H_AAC_NOMEM;
    V2hAac *d=calloc(1,sizeof(*d));if(!d)goto done;
    const AVCodec *codec=avcodec_find_decoder(AV_CODEC_ID_AAC);
    if(!codec || ffcodec(codec)->cb_type!=FF_CODEC_CB_TYPE_DECODE){result=V2H_AAC_UNSUPPORTED;goto failed;}
    d->implementation=ffcodec(codec);d->config=*config;
    d->codec=avcodec_alloc_context3(codec);d->frame=av_frame_alloc();d->packet=av_packet_alloc();
    if(!d->codec || !d->frame || !d->packet)goto failed;
    av_channel_layout_default(&d->codec->ch_layout,(int)config->channels);
    d->codec->sample_rate=(int)config->sample_rate;d->codec->thread_count=1;d->codec->thread_type=0;
    d->codec->err_recognition=AV_EF_EXPLODE;
    if(!config->is_adts) {
        d->codec->extradata=av_mallocz(2+AV_INPUT_BUFFER_PADDING_SIZE);if(!d->codec->extradata)goto failed;
        /* MPEG-4 AudioSpecificConfig: AAC-LC, indexed rate, mono/stereo. */
        uint16_t asc=(uint16_t)((2u<<11)|(rate<<7)|(config->channels<<3));
        d->codec->extradata[0]=(uint8_t)(asc>>8);d->codec->extradata[1]=(uint8_t)asc;d->codec->extradata_size=2;
    }
    int error=avcodec_open2(d->codec,codec,NULL);if(error<0){result=error_status(error);goto failed;}
    *out=d;result=V2H_AAC_OK;goto done;
failed:release(d);
done:v2h_avc_backend_unlock();return result;
}
void v2h_aac_destroy(V2hAac *d)
{if(d){v2h_avc_backend_lock();release(d);v2h_avc_backend_unlock();}}
uint32_t v2h_aac_reset(V2hAac *d)
{
    if(!d)return V2H_AAC_INVALID;
    /* AAC's flush clears overlap samples but retains other stream history,
     * including noise state. ClearContext needs a fresh decoder. Construct
     * first so an allocation failure preserves the current live context. */
    V2hAac *fresh=NULL;uint32_t result=v2h_aac_create(&d->config,&fresh);
    if(result)return result;
    v2h_avc_backend_lock();V2hAac old=*d;*d=*fresh;*fresh=old;release(fresh);v2h_avc_backend_unlock();
    return V2H_AAC_OK;
}
uint32_t v2h_aac_decode(V2hAac *d,const void *data,uint32_t bytes,int16_t *pcm,uint32_t capacity,V2hAacFrame *out,int32_t *internal)
{
    if(!d || !data || !bytes || !pcm || !out || !internal)return V2H_AAC_INVALID;
    if(bytes>(d->config.is_adts?1792u:1536u) || capacity<1024*d->config.channels)return V2H_AAC_LIMIT;
    v2h_avc_backend_lock();uint32_t result=V2H_AAC_BAD_STREAM;int error=av_new_packet(d->packet,(int)bytes);
    if(error<0){result=error_status(error);goto done;}
    memcpy(d->packet->data,data,bytes);av_frame_unref(d->frame);
    int got=0;
    /* FFmpeg's public send API cannot report raw access-unit consumption.
     * This isolated callback ABI is pinned to the reviewed 8.0.1 source. */
    error=d->implementation->cb.decode(d->codec,d->frame,&got,d->packet);
    if(error<0){result=error_status(error);goto done;}
    if(!got || error<=0 || (uint32_t)error>bytes){error=AVERROR_INVALIDDATA;goto done;}
    AVFrame *f=d->frame;
    if(f->format!=AV_SAMPLE_FMT_FLTP || f->nb_samples<1 || f->nb_samples>1024 ||
       f->ch_layout.nb_channels!=(int)d->config.channels || f->sample_rate!=(int)d->config.sample_rate || !f->extended_data) {
        error=AVERROR_INVALIDDATA;goto done;
    }
    if((uint64_t)f->nb_samples*d->config.channels>capacity){result=V2H_AAC_LIMIT;error=AVERROR(EINVAL);goto done;}
    for(uint32_t ch=0;ch<d->config.channels;++ch) {
        if(!f->extended_data[ch]){error=AVERROR_INVALIDDATA;goto done;}
        const float *source=(const float *)f->extended_data[ch];
        for(int sample=0;sample<f->nb_samples;++sample) {
            float value=source[sample];if(!isfinite(value)){error=AVERROR_INVALIDDATA;goto done;}
            int v=value>=32767.0f/32768.0f?32767:value<=-1.0f?-32768:(int)lrintf(value*32768.0f);
            pcm[(uint32_t)sample*d->config.channels+ch]=(int16_t)v;
        }
    }
    *out=(V2hAacFrame){(uint32_t)error,(uint32_t)f->nb_samples,d->config.channels,d->config.sample_rate};
    result=V2H_AAC_OK;error=0;
done:*internal=error;av_packet_unref(d->packet);v2h_avc_backend_unlock();return result;
}
