#include "video_frame.h"
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#if defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && !defined(VITA2HOS_VIDEO_SCALAR)
#include <arm_neon.h>
#define VIDEO_NEON 1
#endif
uint32_t v2h_video_output_size(uint32_t format,uint32_t pitch,uint32_t height,uint32_t *size)
{
    if(!size || !pitch || !height)return V2H_AVC_INVALID;
    uint64_t bytes=(uint64_t)pitch*height;
    if(bytes>UINT32_MAX)return V2H_AVC_LIMIT;
    if(format==0)bytes*=4;
    else if(format==1 || format==2)bytes*=2;
    else if(format==0x10 || format==0x20)bytes+=2*(uint64_t)((pitch+1ull)/2)*((height+1ull)/2);
    else return V2H_AVC_UNSUPPORTED;
    if(bytes>UINT32_MAX)return V2H_AVC_LIMIT;
    *size=(uint32_t)bytes; return V2H_AVC_OK;
}
static uint8_t channel(int value)
{
    /* Clipping before the unsigned shift preserves the old signed division's
     * rounded/clipped result, including negative values, without a divide. */
    value+=32768;
    if(value<=0)return 0;
    if(value>=255*65536)return 255;
    return (uint8_t)((unsigned)value>>16);
}
static void rgb_pixel(uint8_t *p,unsigned format,unsigned alpha,int l,int red,int green,int blue)
{
    uint8_t r=channel(l+red),g=channel(l-green),b=channel(l+blue);
    if(!format) { p[0]=r; p[1]=g; p[2]=b; p[3]=(uint8_t)alpha; }
    else {
        uint16_t pixel=format==1?(uint16_t)((r>>3)|((g>>2)<<5)|((b>>3)<<11)):
            (uint16_t)((r>>3)|((g>>3)<<5)|((b>>3)<<10)|((alpha>=128)<<15));
        p[0]=(uint8_t)pixel; p[1]=(uint8_t)(pixel>>8);
    }
}
#ifdef VIDEO_NEON
static uint8x8_t neon_channel(int32x4_t low,int32x4_t high)
{
    /* Round at the same 16-bit fixed-point boundary, saturate negatives and
     * then clip to bytes. All intermediate products fit signed 32 bits. */
    return vqmovn_u16(vcombine_u16(vqrshrun_n_s32(low,16),vqrshrun_n_s32(high,16)));
}
static void rgba_neon(const uint8_t *y,const uint8_t *u,const uint8_t *v,uint8_t *dst,
                      uint32_t w,uint32_t h,uint32_t cw,uint32_t pitch,unsigned alpha,
                      int yy,int rv,int gu,int gv,int bu,int offset)
{
    for(uint32_t row=0;row<h;row+=2)for(uint32_t col=0;col+8<=w;col+=8) {
        /* Exactly four chroma bytes serve eight pixels. memcpy permits
         * unaligned source planes and never reads beyond the final sample. */
        uint32_t uraw,vraw;
        memcpy(&uraw,u+(size_t)(row/2)*cw+col/2,4);
        memcpy(&vraw,v+(size_t)(row/2)*cw+col/2,4);
        uint8x8_t us=vcreate_u8(uraw),vs=vcreate_u8(vraw);
        int16x8_t d=vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vzip_u8(us,us).val[0])),vdupq_n_s16(128));
        int16x8_t e=vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vzip_u8(vs,vs).val[0])),vdupq_n_s16(128));
        int32x4_t dl=vmovl_s16(vget_low_s16(d)),dh=vmovl_s16(vget_high_s16(d));
        int32x4_t el=vmovl_s16(vget_low_s16(e)),eh=vmovl_s16(vget_high_s16(e));
        int32x4_t rl=vmulq_n_s32(el,rv),rh=vmulq_n_s32(eh,rv);
        int32x4_t gl=vaddq_s32(vmulq_n_s32(dl,gu),vmulq_n_s32(el,gv));
        int32x4_t gh=vaddq_s32(vmulq_n_s32(dh,gu),vmulq_n_s32(eh,gv));
        int32x4_t bl=vmulq_n_s32(dl,bu),bh=vmulq_n_s32(dh,bu);
        for(uint32_t dy=0;dy<2 && row+dy<h;++dy) {
            int16x8_t l=vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vld1_u8(y+(size_t)(row+dy)*w+col))),vdupq_n_s16(offset));
            int32x4_t ll=vmulq_n_s32(vmovl_s16(vget_low_s16(l)),yy),lh=vmulq_n_s32(vmovl_s16(vget_high_s16(l)),yy);
            uint8x8x4_t rgba={{neon_channel(vaddq_s32(ll,rl),vaddq_s32(lh,rh)),
                               neon_channel(vsubq_s32(ll,gl),vsubq_s32(lh,gh)),
                               neon_channel(vaddq_s32(ll,bl),vaddq_s32(lh,bh)),vdup_n_u8((uint8_t)alpha)}};
            vst4_u8(dst+((size_t)(row+dy)*pitch+col)*4,rgba);
        }
    }
}
#endif
uint32_t v2h_video_frame(const V2hAvcFrame *frame,const void *data,uint32_t input_size,const V2hVideoOutput *out)
{
    if(!frame || !data || !out || !out->data || !frame->width || !frame->height)return V2H_AVC_INVALID;
    if(out->format<=2 && (out->coefficient>4 || out->alpha>255))return V2H_AVC_INVALID;
    uint32_t w=frame->width,h=frame->height,cw=(w+1ull)/2,ch=(h+1ull)/2,bytes;
    if(w>4096 || h>4096 || (uint64_t)w*h>(1u<<22))return V2H_AVC_LIMIT;
    uint64_t input=(uint64_t)w*h+2*(uint64_t)cw*ch;
    if(input>input_size || w>out->width || h>out->height || out->pitch<out->width)return V2H_AVC_LIMIT;
    uint32_t result=v2h_video_output_size(out->format,out->pitch,out->height,&bytes);
    if(result!=V2H_AVC_OK)return result;
    if(bytes>out->capacity)return V2H_AVC_LIMIT;
    uintptr_t a=(uintptr_t)data,b=(uintptr_t)out->data;
    if(input>UINTPTR_MAX-a || bytes>UINTPTR_MAX-b || (a<b+bytes && b<a+input))return V2H_AVC_INVALID;
    const uint8_t *y=data,*u=y+(size_t)w*h,*v=u+(size_t)cw*ch;
    uint8_t *dst=out->data;
    if(out->format==0x10 || out->format==0x20) {
        for(uint32_t row=0;row<h;++row)memcpy(dst+(size_t)row*out->pitch,y+(size_t)row*w,w);
        uint32_t cp=(out->pitch+1ull)/2,storage_ch=(out->height+1ull)/2;
        uint8_t *cu=dst+(size_t)out->pitch*out->height,*cv=cu+(size_t)cp*storage_ch;
        for(uint32_t row=0;row<ch;++row) {
            if(out->format==0x10) { memcpy(cu+(size_t)row*cp,u+(size_t)row*cw,cw); memcpy(cv+(size_t)row*cp,v+(size_t)row*cw,cw); }
            else for(uint32_t col=0;col<cw;++col) { cu[(size_t)row*2*cp+col*2]=u[(size_t)row*cw+col]; cu[(size_t)row*2*cp+col*2+1]=v[(size_t)row*cw+col]; }
        }
        return V2H_AVC_OK;
    }
    bool full=out->coefficient?out->coefficient>=3:frame->full_range!=0;
    bool bt709=out->coefficient?out->coefficient==2 || out->coefficient==4:frame->matrix==1;
    int yy=full?65536:76309,rv=full?(bt709?103206:91881):(bt709?117489:104597);
    int gu=full?(bt709?12276:22554):(bt709?13975:25675),gv=full?(bt709?30679:46802):(bt709?34925:53279);
    int bu=full?(bt709?121609:116130):(bt709?138438:132201);
    unsigned bpp=out->format==0?4:2;
    uint32_t first_col=0;
#ifdef VIDEO_NEON
    if(!out->format) {
        rgba_neon(y,u,v,dst,w,h,cw,out->pitch,out->alpha,yy,rv,gu,gv,bu,full?0:16);
        first_col=w&~7u;
    }
#endif
    /* A 4:2:0 chroma sample belongs to up to four luma pixels. Compute its
     * products once; odd display dimensions use the same bounded edge path. */
    for(uint32_t row=0;row<h;row+=2)for(uint32_t col=first_col;col<w;col+=2) {
        int d=(int)u[(size_t)(row/2)*cw+col/2]-128,e=(int)v[(size_t)(row/2)*cw+col/2]-128;
        int red=rv*e,green=gu*d+gv*e,blue=bu*d;
        uint32_t rows=h-row>=2?2:1,cols=w-col>=2?2:1;
        for(uint32_t dy=0;dy<rows;++dy) {
            const uint8_t *luma=y+(size_t)(row+dy)*w+col;
            uint8_t *p=dst+((size_t)(row+dy)*out->pitch+col)*bpp;
            for(uint32_t dx=0;dx<cols;++dx)
                rgb_pixel(p+dx*bpp,out->format,out->alpha,yy*((int)luma[dx]-(full?0:16)),red,green,blue);
        }
    }
    return V2H_AVC_OK;
}
