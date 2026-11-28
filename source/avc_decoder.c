#include "avc_decoder.h"
#include <errno.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/mem.h>

_Static_assert(sizeof(enum AVPixelFormat)==4,"Compile FFmpeg bridge with -fno-short-enums");
_Static_assert(sizeof(enum AVCodecID)==4,"FFmpeg enum ABI");
void v2h_avc_backend_lock(void);
void v2h_avc_backend_unlock(void);
struct V2hAvc {
    AVCodecContext *codec;
    AVFrame *frame;
    AVPacket *packet;
    uint32_t max_width,max_height;
    int held,draining;
};
static uint32_t status(int result)
{
    if(result>=0)return V2H_AVC_OK;
    if(result==AVERROR(EAGAIN))return V2H_AVC_AGAIN;
    if(result==AVERROR_EOF)return V2H_AVC_END;
    if(result==AVERROR(ENOMEM))return V2H_AVC_NOMEM;
    if(result==AVERROR(EINVAL))return V2H_AVC_INVALID;
    return V2H_AVC_BAD_STREAM;
}
static void release(V2hAvc *d)
{
    av_packet_free(&d->packet); av_frame_free(&d->frame); avcodec_free_context(&d->codec); free(d);
}
uint32_t v2h_avc_create(const V2hAvcConfig *config,V2hAvc **out)
{
    if(!config || !out || !config->max_width || !config->max_height ||
        (!config->extradata && config->extradata_size))return V2H_AVC_INVALID;
    if(config->max_width>4096 || config->max_height>4096 ||
        (uint64_t)config->max_width*config->max_height>(1u<<22) || config->extradata_size>(1u<<20))return V2H_AVC_LIMIT;
    v2h_avc_backend_lock();
    V2hAvc *d=calloc(1,sizeof(*d)); uint32_t result=V2H_AVC_NOMEM;
    if(!d)goto done;
    const AVCodec *codec=avcodec_find_decoder(AV_CODEC_ID_H264);
    if(!codec) { result=V2H_AVC_UNSUPPORTED; goto failed; }
    d->codec=avcodec_alloc_context3(codec); d->frame=av_frame_alloc(); d->packet=av_packet_alloc();
    if(!d->codec || !d->frame || !d->packet)goto failed;
    d->max_width=config->max_width; d->max_height=config->max_height;
    d->codec->thread_count=1; d->codec->thread_type=0;
    /* Allow coded macroblock padding while separately checking display bounds. */
    d->codec->max_pixels=(int64_t)((config->max_width+15)&~15u)*((config->max_height+15)&~15u);
    if(config->extradata_size) {
        d->codec->extradata=av_mallocz(config->extradata_size+AV_INPUT_BUFFER_PADDING_SIZE);
        if(!d->codec->extradata)goto failed;
        memcpy(d->codec->extradata,config->extradata,config->extradata_size);
        d->codec->extradata_size=(int)config->extradata_size;
    }
    result=status(avcodec_open2(d->codec,codec,NULL));
    if(result!=V2H_AVC_OK)goto failed;
    *out=d; goto done;
failed: release(d);
done: v2h_avc_backend_unlock(); return result;
}
void v2h_avc_destroy(V2hAvc *d)
{
    if(!d)return;
    v2h_avc_backend_lock(); release(d); v2h_avc_backend_unlock();
}
uint32_t v2h_avc_send(V2hAvc *d,const void *data,uint32_t size,int64_t pts,int64_t dts)
{
    if(!d || !data || !size)return V2H_AVC_INVALID;
    if(size>(16u<<20))return V2H_AVC_LIMIT;
    v2h_avc_backend_lock(); uint32_t result;
    if(d->draining) { result=V2H_AVC_STATE; goto done; }
    if(d->held) { result=V2H_AVC_AGAIN; goto done; }
    result=status(av_new_packet(d->packet,(int)size));
    if(result!=V2H_AVC_OK)goto done;
    memcpy(d->packet->data,data,size); d->packet->pts=pts; d->packet->dts=dts;
    result=status(avcodec_send_packet(d->codec,d->packet)); av_packet_unref(d->packet);
done: v2h_avc_backend_unlock(); return result;
}
uint32_t v2h_avc_drain(V2hAvc *d)
{
    if(!d)return V2H_AVC_INVALID;
    v2h_avc_backend_lock(); uint32_t result;
    if(d->held)result=V2H_AVC_AGAIN;
    else if(d->draining)result=V2H_AVC_OK;
    else { result=status(avcodec_send_packet(d->codec,NULL)); if(result==V2H_AVC_OK || result==V2H_AVC_END)d->draining=1; }
    v2h_avc_backend_unlock(); return result;
}
uint32_t v2h_avc_reset(V2hAvc *d)
{
    if(!d)return V2H_AVC_INVALID;
    v2h_avc_backend_lock(); avcodec_flush_buffers(d->codec); av_frame_unref(d->frame);
    d->held=0; d->draining=0; v2h_avc_backend_unlock(); return V2H_AVC_OK;
}
static uint32_t info(V2hAvc *d,V2hAvcFrame *out)
{
    AVFrame *f=d->frame;
    if(f->format!=AV_PIX_FMT_YUV420P && f->format!=AV_PIX_FMT_YUVJ420P)return V2H_AVC_UNSUPPORTED;
    if(f->width<=0 || f->height<=0)return V2H_AVC_BAD_STREAM;
    if((uint32_t)f->width>d->max_width || (uint32_t)f->height>d->max_height)return V2H_AVC_LIMIT;
    uint32_t w=(uint32_t)f->width,h=(uint32_t)f->height,cw=(w+1)/2,ch=(h+1)/2;
    for(unsigned i=0;i<3;++i) {
        uint32_t width=i?cw:w,height=i?ch:h;
        int64_t stride=f->linesize[i]; if(stride<0)stride=-stride;
        if(!f->data[i] || stride<width || (height>1 && stride>PTRDIFF_MAX/(height-1)))return V2H_AVC_BAD_STREAM;
    }
    *out=(V2hAvcFrame){.pts=f->pts,.width=w,.height=h,.size=w*h+2*cw*ch,
        .full_range=f->color_range==AVCOL_RANGE_JPEG || f->format==AV_PIX_FMT_YUVJ420P,
        .matrix=(uint32_t)f->colorspace,.primaries=(uint32_t)f->color_primaries,.transfer=(uint32_t)f->color_trc};
    return V2H_AVC_OK;
}
uint32_t v2h_avc_frame(V2hAvc *d,V2hAvcFrame *out)
{
    if(!d || !out)return V2H_AVC_INVALID;
    v2h_avc_backend_lock(); uint32_t result=V2H_AVC_OK;
    if(!d->held) { result=status(avcodec_receive_frame(d->codec,d->frame)); if(result==V2H_AVC_OK)d->held=1; }
    if(result==V2H_AVC_OK)result=info(d,out);
    v2h_avc_backend_unlock(); return result;
}
uint32_t v2h_avc_copy(V2hAvc *d,void *output,uint32_t capacity)
{
    if(!d || !output)return V2H_AVC_INVALID;
    v2h_avc_backend_lock(); V2hAvcFrame frame; uint32_t result;
    if(!d->held) { result=V2H_AVC_STATE; goto done; }
    result=info(d,&frame); if(result!=V2H_AVC_OK)goto done;
    if(capacity<frame.size) { result=V2H_AVC_LIMIT; goto done; }
    uint8_t *p=output;
    for(unsigned i=0;i<3;++i) {
        uint32_t width=i?(frame.width+1)/2:frame.width,height=i?(frame.height+1)/2:frame.height;
        for(uint32_t y=0;y<height;++y) {
            memcpy(p,d->frame->data[i]+(ptrdiff_t)y*d->frame->linesize[i],width); p+=width;
        }
    }
    av_frame_unref(d->frame); d->held=0;
done: v2h_avc_backend_unlock(); return result;
}
