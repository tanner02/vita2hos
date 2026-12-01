#include <assert.h>
#include <stdio.h>
#include "../../source/gxm_texture.c"
#include "../../source/gxm_texture_layout.c"
#include "gxm/bc3_probe_oracle.h"

static void check_bc3_probe_bounds(void)
{
    volatile unsigned alpha0=255,alpha1=0,selector=2;
    double ideal=((8U-selector)*alpha0+(selector-1U)*alpha1)/7.0;
    unsigned range=alpha0-alpha1;uint8_t minimum,maximum;
    v2h_bc3_probe_component_interval(ideal,(uint8_t)alpha0,(uint8_t)alpha1,false,
        &minimum,&maximum);
    assert(minimum==210&&maximum==227);
    assert(v2h_bc3_probe_component_matches((uint8_t)minimum,ideal,255,0,false,false));
    assert(v2h_bc3_probe_component_matches((uint8_t)maximum,ideal,255,0,false,false));
    assert(!v2h_bc3_probe_component_matches((uint8_t)(minimum-1),ideal,255,0,false,false));
    assert(!v2h_bc3_probe_component_matches((uint8_t)(maximum+1),ideal,255,0,false,false));
    assert(range==255);

    volatile unsigned rgb0=40,rgb1=210;
    double rgb_ideal=(2.0*rgb0+rgb1)/3.0;
    v2h_bc3_probe_component_interval(rgb_ideal,(uint8_t)rgb0,(uint8_t)rgb1,true,
        &minimum,&maximum);
    assert(minimum==26&&maximum==35); /* Includes one encoded ULP before sRGB transfer. */
    assert(minimum<maximum);
    assert(v2h_bc3_probe_component_matches((uint8_t)minimum,rgb_ideal,40,210,false,true));
    assert(v2h_bc3_probe_component_matches((uint8_t)maximum,rgb_ideal,40,210,false,true));
    assert(minimum>0&&!v2h_bc3_probe_component_matches((uint8_t)(minimum-1),rgb_ideal,40,210,false,true));
    assert(maximum<255&&!v2h_bc3_probe_component_matches((uint8_t)(maximum+1),rgb_ideal,40,210,false,true));

    assert(!v2h_bc3_probe_component_matches(1,0,0,0,false,false));
    assert(!v2h_bc3_probe_component_matches(254,255,255,255,false,false));
    assert(!v2h_bc3_probe_component_matches(1,0,0,0,false,true));
    assert(!v2h_bc3_probe_component_matches(254,255,255,255,false,true));
    assert(v2h_bc3_probe_component_matches(1,1.0/7.0,1,0,false,false));
    assert(v2h_bc3_probe_component_matches(222,222,222,13,true,false));
    assert(!v2h_bc3_probe_component_matches(221,222,222,13,true,false));

    unsigned char range_block[16]={0};range_block[8]=0x00;range_block[9]=0x08;
    double rgba[64],ranges[64];uint8_t e0[64],e1[64],exact[64];
    v2h_bc3_probe_reference_block(range_block,rgba,e0,e1,ranges,exact);
    assert(ranges[0]>8.22&&ranges[0]<8.23); /* Original 5-bit span exceeds promoted8 span. */
}

static void check_bc3_probe_oracle(void)
{
    static const unsigned char known[16]={
        0x10,0xf0,0x88,0xc6,0xfa,0x88,0xc6,0xfa,
        0x00,0xf8,0xe0,0x07,0xe4,0xe4,0xe4,0xe4};
    static const unsigned char expected_alpha[8]={16,240,60,105,150,195,0,255};
    static const unsigned char expected_rgb[4][3]={
        {255,0,0},{0,255,0},{170,85,0},{85,170,0}};
    static const unsigned char known_reverse[16]={
        0xff,0x00,0x88,0xc6,0xfa,0x88,0xc6,0xfa,
        0xe0,0x07,0x00,0xf8,0xe4,0xe4,0xe4,0xe4};
    static const unsigned char expected_alpha_reverse[8]={255,0,218,182,145,109,72,36};
    static const unsigned char expected_rgb_reverse[4][3]={
        {0,255,0},{255,0,0},{85,170,0},{170,85,0}};
    unsigned char decoded[64];
    v2h_bc3_probe_decode_block(known,decoded);
    for(unsigned texel=0;texel<16;texel++) {
        const unsigned char *pixel=decoded+texel*4;
        assert(pixel[0]==expected_rgb[texel&3][0]);
        assert(pixel[1]==expected_rgb[texel&3][1]);
        assert(pixel[2]==expected_rgb[texel&3][2]);
        assert(pixel[3]==expected_alpha[texel&7]);
    }
    v2h_bc3_probe_decode_block(known_reverse,decoded);
    for(unsigned texel=0;texel<16;texel++) {
        const unsigned char *pixel=decoded+texel*4;
        assert(pixel[0]==expected_rgb_reverse[texel&3][0]);
        assert(pixel[1]==expected_rgb_reverse[texel&3][1]);
        assert(pixel[2]==expected_rgb_reverse[texel&3][2]);
        assert(pixel[3]==expected_alpha_reverse[texel&7]);
    }
    double rgba[64],ranges[64];unsigned char e0[64],e1[64],exact[64];
    v2h_bc3_probe_reference_block(known_reverse,rgba,e0,e1,ranges,exact);
    assert(fabs(rgba[2U*4U+3U]-6.0*255.0/7.0)<1e-9); /* Fractional alpha reference. */

    _Alignas(16) unsigned char blocks[V2H_BC3_PROBE_BLOCKS*16],swizzled[sizeof(blocks)];
    unsigned char packed[512];
    v2h_bc3_probe_make_blocks(blocks);
    v2h_bc3_probe_make_swizzled(blocks,swizzled);
    for(unsigned block=0;block<V2H_BC3_PROBE_BLOCKS;block++) {
        uint64_t alpha=v2h_bc3_probe_read_u48(blocks+block*16+2);
        uint32_t color=(uint32_t)blocks[block*16+12]|((uint32_t)blocks[block*16+13]<<8)|
            ((uint32_t)blocks[block*16+14]<<16)|((uint32_t)blocks[block*16+15]<<24);
        unsigned alpha_mask=0,color_mask=0;
        for(unsigned texel=0;texel<16;texel++) {
            alpha_mask|=1U<<((alpha>>(3*texel))&7U);
            color_mask|=1U<<((color>>(2*texel))&3U);
        }
        assert(alpha_mask==0xff&&color_mask==0x0f);
        assert((blocks[block*16]>blocks[block*16+1])==(block%2==0));
    }

    SceGxmTexture texture;GxmTextureLayout layout;
    assert(!sceGxmTextureInitLinear(&texture,blocks,SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR,
        V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT,1));
    assert(!gxm_texture_get_linear_layout((const SceGxmTextureInner *)&texture,&layout));
    assert(layout.format==DkImageFormat_RGBA_BC3&&layout.block_bytes==16&&layout.source_size==128);
    assert(!gxm_texture_pack_linear(&layout,blocks,sizeof(blocks),packed,sizeof(packed)));
    for(unsigned block=0;block<V2H_BC3_PROBE_BLOCKS;block++)
        assert(!memcmp(packed+(block/4)*layout.pitch+(block%4)*16,blocks+block*16,16));

    assert(!sceGxmTextureInitSwizzled(&texture,swizzled,SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR,
        V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT,1));
    assert(!gxm_texture_get_linear_layout((const SceGxmTextureInner *)&texture,&layout));
    assert(!gxm_texture_pack_linear(&layout,swizzled,sizeof(swizzled),packed,sizeof(packed)));
    for(unsigned block=0;block<V2H_BC3_PROBE_BLOCKS;block++)
        assert(!memcmp(packed+(block/4)*layout.pitch+(block%4)*16,blocks+block*16,16));

    assert(!sceGxmTextureSetGammaMode(&texture,SCE_GXM_TEXTURE_GAMMA_BGR));
    assert(!gxm_texture_get_linear_layout((const SceGxmTextureInner *)&texture,&layout));
    assert(layout.format==DkImageFormat_RGBA_BC3_sRGB&&layout.block_bytes==16&&layout.source_size==128);
}

int main(void)
{
    check_bc3_probe_bounds();
    check_bc3_probe_oracle();
    const SceGxmTextureFormat formats[] = {SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR,
        SCE_GXM_TEXTURE_FORMAT_UBC2_ABGR, SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR,
        SCE_GXM_TEXTURE_FORMAT_UBC4_R, SCE_GXM_TEXTURE_FORMAT_SBC4_R,
        SCE_GXM_TEXTURE_FORMAT_UBC5_GR, SCE_GXM_TEXTURE_FORMAT_SBC5_GR};
    const DkImageFormat native[] = {DkImageFormat_RGBA_BC1, DkImageFormat_RGBA_BC2, DkImageFormat_RGBA_BC3,
        DkImageFormat_R_BC4_Unorm, DkImageFormat_R_BC4_Snorm,
        DkImageFormat_RG_BC5_Unorm, DkImageFormat_RG_BC5_Snorm};
    const unsigned sizes[] = {8, 16, 16, 8, 8, 16, 16};
    const unsigned orders[2][8] = {{0,4,1,5,2,6,3,7}, {0,2,1,3,4,6,5,7}};
    SceGxmTexture texture;
    SceGxmTextureInner *inner = (SceGxmTextureInner *)&texture;
    GxmTextureLayout layout;
    GxmTextureMipChain chain;
    unsigned char source[512], destination[512];
    for (unsigned f = 0; f < sizeof(formats) / sizeof(formats[0]); ++f) {
        unsigned bytes = sizes[f];
        for (unsigned shape = 0; shape < 2; ++shape) {
            unsigned width = shape ? 8 : 16, height = shape ? 16 : 8;
            assert(!sceGxmTextureInitSwizzled(&texture, NULL, formats[f], width, height, 1));
            assert(!gxm_texture_get_linear_layout(inner, &layout));
            assert(layout.format == native[f] && layout.block_bytes == bytes && !layout.bytes_per_pixel);
            assert(layout.source_size == 8 * bytes);
            for (unsigned block = 0; block < 8; ++block)
                for (unsigned byte = 0; byte < bytes; ++byte)
                    source[block * bytes + byte] = orders[shape][block] * 16 + byte;
            assert(!gxm_texture_pack_linear(&layout, source, layout.source_size, destination, sizeof(destination)));
            for (unsigned y = 0; y < height / 4; ++y)
                for (unsigned x = 0; x < width / 4; ++x)
                    for (unsigned byte = 0; byte < bytes; ++byte)
                        assert(destination[y * layout.pitch + x * bytes + byte] == (y * (width / 4) + x) * 16 + byte);
        }
        assert(!sceGxmTextureInitSwizzled(&texture, NULL, formats[f], 32, 16, 5));
        assert(!gxm_texture_get_mip_chain(inner, &chain));
        assert(chain.count == 5 && chain.offsets[1] == 32 * bytes && chain.source_size == 44 * bytes);
        assert(chain.levels[4].width == 2 && chain.levels[4].height == 1);
        assert(chain.levels[4].source_size == bytes);
    }
    assert(!sceGxmTextureInitLinear(&texture, NULL, formats[0], 9, 5, 3));
    assert(!gxm_texture_get_mip_chain(inner, &chain));
    assert(chain.offsets[1] == 64 && chain.offsets[2] == 80 && chain.source_size == 96);
    layout = chain.levels[0];
    assert(layout.source_pitch == 32 && layout.source_height == 2 && layout.pitch == 32);
    memset(source, 0xcc, sizeof(source));
    for (unsigned y = 0; y < 2; ++y) memset(source + y * 32, 0x31 + y, 24);
    assert(!gxm_texture_pack_linear(&layout, source, 64, destination, sizeof(destination)));
    for (unsigned y = 0; y < 2; ++y) {
        for (unsigned x = 0; x < 24; ++x) assert(destination[y * 32 + x] == 0x31 + y);
        for (unsigned x = 24; x < 32; ++x) assert(destination[y * 32 + x] == 0);
    }
    memset(destination, 0xa5, sizeof(destination));
    assert((uint32_t)gxm_texture_pack_linear(&layout, source, 63, destination, sizeof(destination)) == SCE_GXM_ERROR_INVALID_VALUE);
    assert(destination[0] == 0xa5);
    assert(!sceGxmTextureInitSwizzled(&texture, NULL, SCE_GXM_TEXTURE_FORMAT_UBC1_1BGR, 1, 1, 1));
    assert(!gxm_texture_get_linear_layout(inner, &layout));
    assert(layout.source_size == 8 && layout.swizzle[3] == DkImageSwizzle_One);
    assert(!sceGxmTextureInitSwizzled(&texture, NULL, SCE_GXM_TEXTURE_FORMAT_SBC4_RRRR, 4, 4, 1));
    assert(!gxm_texture_get_linear_layout(inner, &layout));
    assert(layout.format == DkImageFormat_R_BC4_Snorm);
    for (unsigned i = 0; i < 4; ++i) assert(layout.swizzle[i] == DkImageSwizzle_Red);
    assert(!sceGxmTextureInitSwizzled(&texture, NULL, SCE_GXM_TEXTURE_FORMAT_UBC5_GR, 4, 4, 1));
    assert(!gxm_texture_get_linear_layout(inner, &layout));
    assert(layout.swizzle[0] == DkImageSwizzle_Red && layout.swizzle[1] == DkImageSwizzle_Green);
    assert(layout.swizzle[2] == DkImageSwizzle_Zero && layout.swizzle[3] == DkImageSwizzle_One);
    inner->swizzle_format = 7;
    assert((uint32_t)gxm_texture_get_linear_layout(inner, &layout) == SCE_GXM_ERROR_INVALID_VALUE);
    assert(!sceGxmTextureInitTiled(&texture, NULL, formats[0], 32, 32, 1));
    assert((uint32_t)gxm_texture_get_linear_layout(inner, &layout) == SCE_GXM_ERROR_UNSUPPORTED);
    puts("BC texture format, block order, padding and mip-tail checks passed.");
}
