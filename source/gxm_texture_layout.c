#include <string.h>

#include "gxm/texture_layout.h"
#ifdef __SWITCH__
#include <stdatomic.h>
#include "log.h"
#include "media_probe.h"
static atomic_uint yuv_descriptor_records;
static atomic_uint rejected_descriptor_records;
static void trace_rejected_descriptor(const SceGxmTextureInner *texture, unsigned level, int error)
{
    if (!media_probe_active()) return;
    unsigned count=atomic_load_explicit(&rejected_descriptor_records,memory_order_relaxed);
    if (count>=16) return;
    count=atomic_fetch_add_explicit(&rejected_descriptor_records,1,memory_order_relaxed);
    if (count>=16) return;
    uint32_t words[4];memcpy(words,texture,sizeof(words));
    LOG("GXM_TEXTURE_REJECT level=%u error=0x%08x type=0x%08x base=0x%08x swizzle=%u width_field=%u height_field=%u width_base2=%u height_base2=%u mips=%u mip_filter=%u min=%u mag=%u gamma=%u uaddr=%u vaddr=%u words=%08x,%08x,%08x,%08x",
        level,(unsigned)error,(unsigned)texture->type<<29,
        ((unsigned)texture->base_format<<24)|((unsigned)texture->format0<<31),
        (unsigned)texture->swizzle_format,(unsigned)texture->width,(unsigned)texture->height,
        (unsigned)texture->width_base2,(unsigned)texture->height_base2,
        (unsigned)texture->mip_count,(unsigned)texture->mip_filter,
        (unsigned)texture->min_filter,(unsigned)texture->mag_filter,(unsigned)texture->gamma_mode,
        (unsigned)texture->uaddr_mode,(unsigned)texture->vaddr_mode,
        words[0],words[1],words[2],words[3]);
}
static void trace_yuv_descriptor(const SceGxmTextureInner *texture,uint32_t format,uint32_t type)
{
    unsigned count=atomic_load_explicit(&yuv_descriptor_records,memory_order_relaxed);
    if(count>=4 || !media_probe_active())return;
    count=atomic_fetch_add_explicit(&yuv_descriptor_records,1,memory_order_relaxed);
    if(count>=4)return;
    uint32_t words[4];memcpy(words,texture,sizeof(words));char line[320];
    int n=snprintf(line,sizeof(line),"GXM_YUV_DESCRIPTOR format=0x%08x type=0x%08x width=%u height=%u mips=%u mip_filter=%u min=%u mag=%u gamma=%u uaddr=%u vaddr=%u words=%08x,%08x,%08x,%08x",
        (unsigned)format,(unsigned)type,(unsigned)texture->width+1,(unsigned)texture->height+1,
        (unsigned)texture->mip_count,(unsigned)texture->mip_filter,(unsigned)texture->min_filter,(unsigned)texture->mag_filter,
        (unsigned)texture->gamma_mode,(unsigned)texture->uaddr_mode,(unsigned)texture->vaddr_mode,
        (unsigned)words[0],(unsigned)words[1],(unsigned)words[2],(unsigned)words[3]);
    if(n>0 && (unsigned)n<sizeof(line)){media_probe_record("%s",line);LOG("%s",line);}
}
#endif
#if defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__ && !defined(VITA2HOS_YUV_SCALAR)
#include <arm_neon.h>
#define GXM_YUV_NEON 1
#endif

#define R DkImageSwizzle_Red
#define G DkImageSwizzle_Green
#define B DkImageSwizzle_Blue
#define A DkImageSwizzle_Alpha
#define Z DkImageSwizzle_Zero
#define O DkImageSwizzle_One

static const DkImageSwizzle swizzle1[8][4] = {
    {R,Z,Z,O}, {R,Z,Z,Z}, {R,O,O,O}, {R,R,R,R},
    {R,R,R,Z}, {R,R,R,O}, {Z,Z,Z,R}, {O,O,O,R},
};
static const DkImageSwizzle swizzle2[6][4] = {
    {R,G,Z,O}, {R,G,Z,Z}, {R,R,R,G}, {G,G,G,R}, {R,G,R,G}, {G,R,Z,Z},
};
static const DkImageSwizzle swizzle4[8][4] = {
    {R,G,B,A}, {B,G,R,A}, {A,B,G,R}, {G,B,A,R},
    {R,G,B,O}, {B,G,R,O}, {A,B,G,O}, {G,B,A,O},
};

#undef R
#undef G
#undef B
#undef A
#undef Z
#undef O

static uint32_t next_power_of_two(uint32_t value)
{
    uint32_t result = 1;
    while (result < value)
        result <<= 1;
    return result;
}

int gxm_texture_get_linear_layout(const SceGxmTextureInner *texture, GxmTextureLayout *layout)
{
    if (!texture || !layout)
        return SCE_GXM_ERROR_INVALID_POINTER;
    const uint32_t type = (uint32_t)texture->type << 29;
    const uint32_t base = ((uint32_t)texture->base_format << 24) |
                          ((uint32_t)texture->format0 << 31);
    if (type != SCE_GXM_TEXTURE_LINEAR && type != SCE_GXM_TEXTURE_LINEAR_STRIDED &&
        type != SCE_GXM_TEXTURE_SWIZZLED && type != SCE_GXM_TEXTURE_SWIZZLED_ARBITRARY &&
        type != SCE_GXM_TEXTURE_TILED)
        return SCE_GXM_ERROR_UNSUPPORTED;
    if (type != SCE_GXM_TEXTURE_LINEAR_STRIDED && texture->mip_filter != 0)
        return SCE_GXM_ERROR_UNSUPPORTED;
    if (texture->mag_filter > SCE_GXM_TEXTURE_FILTER_LINEAR ||
        (type != SCE_GXM_TEXTURE_LINEAR_STRIDED &&
         texture->min_filter > SCE_GXM_TEXTURE_FILTER_LINEAR))
        return SCE_GXM_ERROR_UNSUPPORTED;
    if (texture->uaddr_mode == SCE_GXM_TEXTURE_ADDR_REPEAT_IGNORE_BORDER ||
        texture->uaddr_mode >= SCE_GXM_TEXTURE_ADDR_CLAMP_IGNORE_BORDER ||
        texture->vaddr_mode == SCE_GXM_TEXTURE_ADDR_REPEAT_IGNORE_BORDER ||
        texture->vaddr_mode >= SCE_GXM_TEXTURE_ADDR_CLAMP_IGNORE_BORDER)
        return SCE_GXM_ERROR_UNSUPPORTED;

    GxmTextureLayout result = {0};
    uint32_t bytes, components;
    if(base==SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P2 || base==SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P3) {
        if((type!=SCE_GXM_TEXTURE_LINEAR && type!=SCE_GXM_TEXTURE_LINEAR_STRIDED) ||
           texture->gamma_mode || (type!=SCE_GXM_TEXTURE_LINEAR_STRIDED && texture->mip_count && texture->mip_count!=15))
            return SCE_GXM_ERROR_UNSUPPORTED;
        if(texture->swizzle_format>3)return SCE_GXM_ERROR_INVALID_VALUE;
        result.width=texture->width+1;result.height=texture->height+1;
        result.source_pitch=type==SCE_GXM_TEXTURE_LINEAR_STRIDED?
            ((texture->mip_filter|(texture->min_filter<<1)|(texture->mip_count<<3)|(texture->lod_bias<<7))+1U)*4U:
            (result.width+7)&~7U;
        if(result.source_pitch<result.width)return SCE_GXM_ERROR_INVALID_VALUE;
        result.source_type=type;result.source_width=result.source_pitch;result.source_height=result.height;
        result.source_size=result.source_pitch*(result.height+((result.height+1)/2));
        result.format=DkImageFormat_RGBA8_Unorm;result.bytes_per_pixel=4;
        result.pitch=(result.width*4+31)&~31U;result.size=result.pitch*result.height;
        result.yuv_format=base|(texture->swizzle_format<<12);result.yuv_profile=texture->swizzle_format>>1;
        memcpy(result.swizzle,swizzle4[0],sizeof(result.swizzle));*layout=result;return 0;
    }
    switch (base) {
#define FORMAT(gxm, dk, bpp, count) \
    case SCE_GXM_TEXTURE_BASE_FORMAT_##gxm: \
        result.format = DkImageFormat_##dk; bytes = bpp; components = count; break
    FORMAT(U8, R8_Unorm, 1, 1);
    FORMAT(S8, R8_Snorm, 1, 1);
    FORMAT(U16, R16_Unorm, 2, 1);
    FORMAT(S16, R16_Snorm, 2, 1);
    FORMAT(F16, R16_Float, 2, 1);
    FORMAT(F32, R32_Float, 4, 1);
    FORMAT(U8U8, RG8_Unorm, 2, 2);
    FORMAT(S8S8, RG8_Snorm, 2, 2);
    FORMAT(U16U16, RG16_Unorm, 4, 2);
    FORMAT(S16S16, RG16_Snorm, 4, 2);
    FORMAT(F16F16, RG16_Float, 4, 2);
    FORMAT(F32F32, RG32_Float, 8, 2);
    FORMAT(U8U8U8U8, RGBA8_Unorm, 4, 4);
    FORMAT(S8S8S8S8, RGBA8_Snorm, 4, 4);
    FORMAT(U16U16U16U16, RGBA16_Unorm, 8, 4);
    FORMAT(S16S16S16S16, RGBA16_Snorm, 8, 4);
    FORMAT(F16F16F16F16, RGBA16_Float, 8, 4);
    case SCE_GXM_TEXTURE_BASE_FORMAT_UBC1:
        result.format = DkImageFormat_RGBA_BC1; bytes = 8; components = 4; result.block_bytes = 8; break;
    case SCE_GXM_TEXTURE_BASE_FORMAT_UBC2:
        result.format = DkImageFormat_RGBA_BC2; bytes = 16; components = 4; result.block_bytes = 16; break;
    case SCE_GXM_TEXTURE_BASE_FORMAT_UBC3:
        result.format = DkImageFormat_RGBA_BC3; bytes = 16; components = 4; result.block_bytes = 16; break;
    case SCE_GXM_TEXTURE_BASE_FORMAT_UBC4:
        result.format = DkImageFormat_R_BC4_Unorm; bytes = 8; components = 1; result.block_bytes = 8; break;
    case SCE_GXM_TEXTURE_BASE_FORMAT_SBC4:
        result.format = DkImageFormat_R_BC4_Snorm; bytes = 8; components = 1; result.block_bytes = 8; break;
    case SCE_GXM_TEXTURE_BASE_FORMAT_UBC5:
        result.format = DkImageFormat_RG_BC5_Unorm; bytes = 16; components = 2; result.block_bytes = 16; break;
    case SCE_GXM_TEXTURE_BASE_FORMAT_SBC5:
        result.format = DkImageFormat_RG_BC5_Snorm; bytes = 16; components = 2; result.block_bytes = 16; break;
#undef FORMAT
    default:
        return SCE_GXM_ERROR_UNSUPPORTED;
    }

    if (texture->gamma_mode != 0) {
        if (texture->gamma_mode != (SCE_GXM_TEXTURE_GAMMA_BGR >> 27) &&
            texture->gamma_mode != (SCE_GXM_TEXTURE_GAMMA_GR >> 27))
            return SCE_GXM_ERROR_UNSUPPORTED;
        /* Maxwell has no R8/RG8 sRGB image format. Expand encoded channels
         * without quantizing decoded values on the CPU; hardware decodes
         * before filtering and descriptor swizzling. For RG with gamma R,
         * carry the unchanged G in native alpha, which sRGB does not decode. */
        if (result.format == DkImageFormat_R8_Unorm || result.format == DkImageFormat_RG8_Unorm) {
            result.gamma_expand=texture->gamma_mode;
            result.format=DkImageFormat_RGBA8_Unorm_sRGB;
        } else {
            if (texture->gamma_mode != (SCE_GXM_TEXTURE_GAMMA_BGR >> 27))
                return SCE_GXM_ERROR_UNSUPPORTED;
            switch (result.format) {
            case DkImageFormat_RGBA8_Unorm: result.format = DkImageFormat_RGBA8_Unorm_sRGB; break;
            case DkImageFormat_RGBA_BC1: result.format = DkImageFormat_RGBA_BC1_sRGB; break;
            case DkImageFormat_RGBA_BC2: result.format = DkImageFormat_RGBA_BC2_sRGB; break;
            case DkImageFormat_RGBA_BC3: result.format = DkImageFormat_RGBA_BC3_sRGB; break;
            default: return SCE_GXM_ERROR_UNSUPPORTED;
            }
        }
    }

    const uint32_t swizzle = texture->swizzle_format;
    if (components == 2) {
        if (swizzle >= 6)
            return SCE_GXM_ERROR_INVALID_VALUE;
        memcpy(result.swizzle, swizzle2[swizzle], sizeof(result.swizzle));
    } else {
        memcpy(result.swizzle, components == 1 ? swizzle1[swizzle] : swizzle4[swizzle],
               sizeof(result.swizzle));
    }
    if (result.gamma_expand == 1 && components == 2)
        for (unsigned i=0;i<4;++i)
            if (result.swizzle[i] == DkImageSwizzle_Green) result.swizzle[i]=DkImageSwizzle_Alpha;

    result.source_type = type;
    result.bytes_per_pixel = result.block_bytes ? 0 : bytes;
    if (result.block_bytes && (type == SCE_GXM_TEXTURE_LINEAR_STRIDED || type == SCE_GXM_TEXTURE_TILED))
        return SCE_GXM_ERROR_UNSUPPORTED;
    if (type == SCE_GXM_TEXTURE_SWIZZLED) {
        if (texture->width_base2 > 12 || texture->height_base2 > 12)
            return SCE_GXM_ERROR_INVALID_VALUE;
        result.width = 1U << texture->width_base2;
        result.height = 1U << texture->height_base2;
    } else {
        result.width = texture->width + 1;
        result.height = texture->height + 1;
    }
    result.source_width = result.width;
    result.source_height = result.height;
    if (type == SCE_GXM_TEXTURE_LINEAR_STRIDED) {
        result.source_pitch = ((texture->mip_filter | (texture->min_filter << 1) |
                        (texture->mip_count << 3) | (texture->lod_bias << 7)) + 1) * 4;
        if (result.source_pitch < result.width * bytes)
            return SCE_GXM_ERROR_INVALID_VALUE;
    } else if (type == SCE_GXM_TEXTURE_SWIZZLED || type == SCE_GXM_TEXTURE_SWIZZLED_ARBITRARY) {
        result.source_width = next_power_of_two(result.width);
        result.source_height = next_power_of_two(result.height);
        result.source_pitch = result.source_width * bytes;
    } else if (type == SCE_GXM_TEXTURE_TILED) {
        result.source_width = (result.width + 31) & ~31U;
        result.source_height = (result.height + 31) & ~31U;
        result.source_pitch = result.source_width * bytes;
    } else {
        result.source_pitch = ((result.width + 7) & ~7U) * bytes;
    }
    if (result.block_bytes) {
        if (type == SCE_GXM_TEXTURE_LINEAR) result.source_width = (result.width + 7) & ~7U;
        result.source_width = (result.source_width + 3) / 4;
        result.source_height = (result.source_height + 3) / 4;
        result.source_pitch = result.source_width * bytes;
    }
    result.source_size = result.source_pitch * result.source_height;
    /* A staging copy makes small source rows representable by Maxwell's
     * 32-byte stride units without changing how source pixels are addressed. */
    result.pitch = (result.width * (result.gamma_expand ? 4 : bytes) + 31) & ~31U;
    if ((type == SCE_GXM_TEXTURE_LINEAR || type == SCE_GXM_TEXTURE_LINEAR_STRIDED) &&
        !result.gamma_expand && result.source_pitch % 32 == 0)
        result.pitch = result.source_pitch;
    result.size = result.pitch * result.height;
    if (result.block_bytes) {
        result.pitch = (((result.width + 3) / 4) * bytes + 31) & ~31U;
        result.size = result.pitch * ((result.height + 3) / 4);
    }
    *layout = result;
    return 0;
}

int gxm_texture_get_mip_chain(const SceGxmTextureInner *texture, GxmTextureMipChain *chain)
{
    if (!chain) return SCE_GXM_ERROR_INVALID_POINTER;
    memset(chain, 0, sizeof(*chain));
    if (!texture) return SCE_GXM_ERROR_INVALID_POINTER;
    SceGxmTextureInner level = *texture;
    uint32_t type = (uint32_t)texture->type << 29;
#ifdef __SWITCH__
    uint32_t base=((uint32_t)texture->base_format<<24)|((uint32_t)texture->format0<<31);
    if(base==SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P2 || base==SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P3)
        trace_yuv_descriptor(texture,base|(texture->swizzle_format<<12),type);
#endif
    /* Strided textures reuse the sampler fields to encode row stride. */
    if (type != SCE_GXM_TEXTURE_LINEAR_STRIDED) level.mip_filter = 0;
    GxmTextureMipChain result = {0};
    int ret = gxm_texture_get_linear_layout(&level, &result.levels[0]);
    if (ret) {
#ifdef __SWITCH__
        trace_rejected_descriptor(texture,0,ret);
#endif
        return ret;
    }
    if(result.levels[0].yuv_format) {
        result.count=1;result.source_size=result.levels[0].source_size;*chain=result;return 0;
    }
    uint32_t width = result.levels[0].width, height = result.levels[0].height;
    uint32_t count = type == SCE_GXM_TEXTURE_LINEAR_STRIDED ? 1 : (texture->mip_count + 1) & 15;
    if (!count) count = 1;
    uint32_t shortest = width < height ? width : height, maximum = 0;
    while (shortest) { ++maximum; shortest >>= 1; }
    if (count > maximum) count = maximum;
    if (count > GXM_TEXTURE_MAX_MIP_LEVELS) return SCE_GXM_ERROR_INVALID_VALUE;

    /* The pinned renderer advances levels using a power-of-two allocation
     * footprint. Visible dimensions and row pitches can be smaller. */
    uint32_t storage_width = next_power_of_two(width), storage_height = next_power_of_two(height);
    uint64_t offset = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (i) {
            if (type == SCE_GXM_TEXTURE_SWIZZLED) {
                level.width_base2 = texture->width_base2 - i;
                level.height_base2 = texture->height_base2 - i;
            } else {
                level.width = (width >> i) - 1;
                level.height = (height >> i) - 1;
            }
            ret = gxm_texture_get_linear_layout(&level, &result.levels[i]);
            if (ret) {
#ifdef __SWITCH__
                trace_rejected_descriptor(texture,i,ret);
#endif
                return ret;
            }
        }
        uint64_t end = offset + result.levels[i].source_size;
        if (end > UINT32_MAX) return SCE_GXM_ERROR_INVALID_VALUE;
        result.offsets[i] = (uint32_t)offset;
        result.source_size = (uint32_t)end;
        uint32_t row = storage_width, rows = storage_height;
        if (type == SCE_GXM_TEXTURE_LINEAR) row = (row + 7) & ~7U;
        if (type == SCE_GXM_TEXTURE_TILED) { row = (row + 31) & ~31U; rows = (rows + 31) & ~31U; }
        if (result.levels[i].block_bytes) {
            row = (row + 3) / 4; rows = (rows + 3) / 4;
            offset += (uint64_t)row * rows * result.levels[i].block_bytes;
        } else {
            offset += (uint64_t)row * rows * result.levels[i].bytes_per_pixel;
        }
        storage_width >>= 1; storage_height >>= 1;
    }
    result.count = count;
    *chain = result;
    return 0;
}

bool gxm_texture_native_one_gob(const GxmTextureLayout *layout)
{
    if (!layout) return false;
    uint32_t rows=layout->block_bytes ? layout->height/4+(layout->height%4!=0) : layout->height;
    return rows>=6 && rows<=8;
}

static uint32_t spread_bits(uint32_t value)
{
    value = (value | (value << 8)) & 0x00ff00ffU;
    value = (value | (value << 4)) & 0x0f0f0f0fU;
    value = (value | (value << 2)) & 0x33333333U;
    return (value | (value << 1)) & 0x55555555U;
}

static unsigned char yuv_channel(int value)
{
    value+=32768;
    if(value<=0)return 0;
    if(value>=255*65536)return 255;
    return (unsigned char)((unsigned)value>>16);
}

#ifdef GXM_YUV_NEON
static uint8x8_t yuv_neon_channel(int32x4_t low,int32x4_t high)
{return vqmovn_u16(vcombine_u16(vqrshrun_n_s32(low,16),vqrshrun_n_s32(high,16)));}
static void pack_yuv_neon(const GxmTextureLayout *l,const unsigned char *src,unsigned char *dst,
    const unsigned char *u,const unsigned char *v,const unsigned char *chroma,bool planar,bool vu,
    int yy,int rv,int gu,int gv,int bu,int offset)
{
    for(uint32_t row=0;row<l->height;row+=2)for(uint32_t col=0;col+8<=l->width;col+=8) {
        uint8x8_t us,vs;
        if(planar) {
            uint32_t uraw,vraw;size_t at=(size_t)(row/2)*(l->source_pitch/2)+col/2;
            memcpy(&uraw,u+at,4);memcpy(&vraw,v+at,4);us=vcreate_u8(uraw);vs=vcreate_u8(vraw);
        } else {
            /* Four complete UV/VU pairs, without touching row padding. */
            uint8x8_t pairs=vld1_u8(chroma+(size_t)(row/2)*l->source_pitch+col);
            uint8x8x2_t split=vuzp_u8(pairs,pairs);us=split.val[vu?1:0];vs=split.val[vu?0:1];
        }
        int16x8_t d=vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vzip_u8(us,us).val[0])),vdupq_n_s16(128));
        int16x8_t e=vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vzip_u8(vs,vs).val[0])),vdupq_n_s16(128));
        int32x4_t dl=vmovl_s16(vget_low_s16(d)),dh=vmovl_s16(vget_high_s16(d));
        int32x4_t el=vmovl_s16(vget_low_s16(e)),eh=vmovl_s16(vget_high_s16(e));
        int32x4_t rl=vmulq_n_s32(el,rv),rh=vmulq_n_s32(eh,rv);
        int32x4_t gl=vaddq_s32(vmulq_n_s32(dl,gu),vmulq_n_s32(el,gv));
        int32x4_t gh=vaddq_s32(vmulq_n_s32(dh,gu),vmulq_n_s32(eh,gv));
        int32x4_t bl=vmulq_n_s32(dl,bu),bh=vmulq_n_s32(dh,bu);
        for(uint32_t dy=0;dy<2 && row+dy<l->height;++dy) {
            int16x8_t y=vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vld1_u8(src+(size_t)(row+dy)*l->source_pitch+col))),vdupq_n_s16(offset));
            int32x4_t yl=vmulq_n_s32(vmovl_s16(vget_low_s16(y)),yy),yh=vmulq_n_s32(vmovl_s16(vget_high_s16(y)),yy);
            uint8x8x4_t rgba={{yuv_neon_channel(vaddq_s32(yl,rl),vaddq_s32(yh,rh)),
                yuv_neon_channel(vsubq_s32(yl,gl),vsubq_s32(yh,gh)),yuv_neon_channel(vaddq_s32(yl,bl),vaddq_s32(yh,bh)),vdup_n_u8(255)}};
            vst4_u8(dst+(size_t)(row+dy)*l->pitch+col*4,rgba);
        }
    }
}
#endif

static int pack_yuv(const GxmTextureLayout *layout,const unsigned char *src,unsigned char *dst)
{
    if(layout->yuv_profile>3)return SCE_GXM_ERROR_INVALID_VALUE;
    bool full=layout->yuv_profile>=2,bt709=(layout->yuv_profile&1)!=0;
    bool planar=(layout->yuv_format&0xff000000)==SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P3;
    /* Native mapping: P2 YVU is NV12 (UV bytes), whereas P3 YVU selects
     * V then U planes. Do not infer a shared byte order from these names. */
    bool vu=planar?(layout->yuv_format&0x1000)!=0:(layout->yuv_format&0x1000)==0;
    const uint32_t pitch=layout->source_pitch,ch=(layout->height+1)/2;
    const unsigned char *chroma=src+(size_t)pitch*layout->height;
    const unsigned char *u=chroma+(planar?(vu?(size_t)(pitch/2)*ch:0):(unsigned)vu);
    const unsigned char *v=chroma+(planar?(vu?0:(size_t)(pitch/2)*ch):(unsigned)!vu);
    int yy=full?65536:76309,rv=full?(bt709?103206:91881):(bt709?117489:104597);
    int gu=full?(bt709?12276:22554):(bt709?13975:25675),gv=full?(bt709?30679:46802):(bt709?34925:53279);
    int bu=full?(bt709?121609:116130):(bt709?138438:132201);
    memset(dst,0,layout->size);
    uint32_t first_col=0;
#ifdef GXM_YUV_NEON
    pack_yuv_neon(layout,src,dst,u,v,chroma,planar,vu,yy,rv,gu,gv,bu,full?0:16);
    first_col=layout->width&~7U;
#endif
    for(uint32_t row=0;row<layout->height;row+=2)for(uint32_t col=first_col;col<layout->width;col+=2) {
        size_t index=planar?(size_t)(row/2)*(pitch/2)+col/2:(size_t)(row/2)*pitch+col;
        int d=(int)u[index]-128,e=(int)v[index]-128,red=rv*e,green=gu*d+gv*e,blue=bu*d;
        for(uint32_t dy=0;dy<2 && row+dy<layout->height;++dy)for(uint32_t dx=0;dx<2 && col+dx<layout->width;++dx) {
            int l=yy*((int)src[(size_t)(row+dy)*pitch+col+dx]-(full?0:16));
            unsigned char *pixel=dst+(size_t)(row+dy)*layout->pitch+(col+dx)*4;
            pixel[0]=yuv_channel(l+red);pixel[1]=yuv_channel(l-green);pixel[2]=yuv_channel(l+blue);pixel[3]=255;
        }
    }
    return 0;
}

int gxm_texture_pack_linear(const GxmTextureLayout *layout, const void *source, size_t source_size,
                            void *destination, size_t destination_size)
{
    if (!layout || !source || !destination)
        return SCE_GXM_ERROR_INVALID_POINTER;
    if (source_size < layout->source_size || destination_size < layout->size)
        return SCE_GXM_ERROR_INVALID_VALUE;
    if (layout->gamma_expand &&
        ((layout->gamma_expand!=1 && layout->gamma_expand!=3) || layout->block_bytes ||
         !layout->bytes_per_pixel || layout->bytes_per_pixel>2 ||
         (uint64_t)layout->width*4>layout->pitch))
        return SCE_GXM_ERROR_INVALID_VALUE;

    const unsigned char *src = source;
    unsigned char *dst = destination;
    if(layout->yuv_format)return pack_yuv(layout,src,dst);
    const uint32_t bytes = layout->block_bytes ? layout->block_bytes : layout->bytes_per_pixel;
    const uint32_t width = layout->block_bytes ? (layout->width + 3) / 4 : layout->width;
    const uint32_t height = layout->block_bytes ? (layout->height + 3) / 4 : layout->height;
    memset(dst, 0, layout->size);
    if (layout->source_type == SCE_GXM_TEXTURE_LINEAR ||
        layout->source_type == SCE_GXM_TEXTURE_LINEAR_STRIDED) {
        for (uint32_t y = 0; y < height; y++)
            memcpy(dst + y * layout->pitch, src + y * layout->source_pitch, width * bytes);
    } else if (layout->source_type == SCE_GXM_TEXTURE_TILED) {
        const uint32_t tiles_per_row = layout->source_width / 32;
        for (uint32_t y = 0; y < height; y++) {
            for (uint32_t x = 0; x < layout->width; x += 32) {
                uint32_t count = layout->width - x < 32 ? layout->width - x : 32;
                uint32_t offset = ((y / 32) * tiles_per_row + x / 32) * 1024 + (y % 32) * 32;
                memcpy(dst + y * layout->pitch + x * bytes, src + offset * bytes, count * bytes);
            }
        }
    } else if (layout->source_type == SCE_GXM_TEXTURE_SWIZZLED ||
               layout->source_type == SCE_GXM_TEXTURE_SWIZZLED_ARBITRARY) {
        uint32_t minimum = layout->source_width < layout->source_height
                               ? layout->source_width : layout->source_height;
        uint32_t bits = 0;
        while ((1U << bits) < minimum)
            bits++;
        /* X uses odd Morton bits within the square, then contiguous bits in
         * the rectangular tail. Subtracting the mask and masking again advances
         * one coordinate with carry across those selected bit positions. */
        const uint32_t x_mask = (spread_bits(minimum - 1) << 1) | (~0U << (2 * bits));
        /* Keep memcpy's size constant in the texel loop so the compiler can
         * use inline loads/stores, including for unaligned source addresses.
         * The generic branch preserves support for other element sizes. */
#define PACK_SWIZZLED(element_bytes) do { \
        for (uint32_t y = 0; y < height; y++) { \
            uint32_t y_part = spread_bits(y & (minimum - 1)); \
            y_part |= (y >> bits) << (2 * bits); \
            uint32_t x_part = 0; \
            for (uint32_t x = 0; x < width; x++) { \
                uint32_t index = y_part | x_part; \
                memcpy(dst + y * layout->pitch + x * (element_bytes), \
                       src + index * (element_bytes), (element_bytes)); \
                x_part = (x_part - x_mask) & x_mask; \
            } \
        } \
    } while (0)
        switch (bytes) {
        case 1: PACK_SWIZZLED(1); break;
        case 2: PACK_SWIZZLED(2); break;
        case 4: PACK_SWIZZLED(4); break;
        case 8: PACK_SWIZZLED(8); break;
        case 16: PACK_SWIZZLED(16); break;
        default: PACK_SWIZZLED(bytes); break;
        }
#undef PACK_SWIZZLED
    } else {
        return SCE_GXM_ERROR_UNSUPPORTED;
    }
    if (layout->gamma_expand) {
        /* Each row currently contains unpacked source bytes. Expand backwards
         * in that row so writing RGBA never overwrites a remaining source. */
        for (uint32_t y=0;y<height;++y) {
            unsigned char *row=dst+y*layout->pitch;
            for (uint32_t x=width;x--;) {
                unsigned r=row[x*bytes],g=bytes==2 ? row[x*bytes+1] : 0;
                row[x*4]=r;
                row[x*4+1]=layout->gamma_expand==3 ? g : 0;
                row[x*4+2]=0;
                row[x*4+3]=bytes==2 && layout->gamma_expand==1 ? g : 255;
            }
        }
    }
    return 0;
}
