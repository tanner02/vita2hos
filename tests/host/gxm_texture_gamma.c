#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../source/gxm_texture.c"
#include "../../source/gxm_texture_layout.c"

int main(void)
{
    const unsigned kinds[]={SCE_GXM_TEXTURE_LINEAR,SCE_GXM_TEXTURE_LINEAR_STRIDED,
        SCE_GXM_TEXTURE_SWIZZLED,SCE_GXM_TEXTURE_SWIZZLED_ARBITRARY,SCE_GXM_TEXTURE_TILED};
    unsigned checks=0;
    for(unsigned channels=1;channels<=2;++channels)for(unsigned k=0;k<5;++k)
    for(unsigned gamma=1;gamma<=3;gamma+=2) {
        SceGxmTexture texture;
        SceGxmTextureFormat format=channels==1 ? SCE_GXM_TEXTURE_FORMAT_L8 : SCE_GXM_TEXTURE_FORMAT_U8U8_00GR;
        unsigned width=k==3?7:8,height=k==3?5:8;
        if(k==0)assert(!sceGxmTextureInitLinear(&texture,NULL,format,width,height,1));
        else if(k==1)assert(!sceGxmTextureInitLinearStrided(&texture,NULL,format,width,height,32));
        else if(k==2)assert(!sceGxmTextureInitSwizzled(&texture,NULL,format,width,height,1));
        else if(k==3)assert(!sceGxmTextureInitSwizzledArbitrary(&texture,NULL,format,width,height,1));
        else assert(!sceGxmTextureInitTiled(&texture,NULL,format,width,height,1));
        GxmTextureLayout plain,converted;
        SceGxmTextureInner *inner=(void *)&texture;
        assert(!gxm_texture_get_linear_layout(inner,&plain));
        assert(!sceGxmTextureSetGammaMode(&texture,(SceGxmTextureGammaMode)(gamma<<27)));
        assert(!gxm_texture_get_linear_layout(inner,&converted));
        assert(converted.source_type==kinds[k] && converted.gamma_expand==gamma);
        assert(converted.format==DkImageFormat_RGBA8_Unorm_sRGB && converted.bytes_per_pixel==channels);
        assert(converted.source_pitch==plain.source_pitch && converted.source_size==plain.source_size);
        assert(converted.pitch==32 && converted.size==32*height);
        unsigned char input[4096],linear[4096],output[4096];
        for(unsigned i=0;i<sizeof(input);++i)input[i]=(unsigned char)(i*37+11);
        memset(output,0xa5,sizeof(output));
        assert(!gxm_texture_pack_linear(&plain,input,sizeof(input),linear,sizeof(linear)));
        assert(!gxm_texture_pack_linear(&converted,input,sizeof(input),output,sizeof(output)));
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
            unsigned r=linear[y*plain.pitch+x*channels];
            unsigned g=channels==2?linear[y*plain.pitch+x*channels+1]:0;
            unsigned char *p=output+y*converted.pitch+x*4;
            assert(p[0]==r && p[1]==(gamma==3?g:0) && p[2]==0);
            assert(p[3]==(channels==2 && gamma==1?g:255));
        }
        for(unsigned i=converted.size;i<sizeof(output);++i)assert(output[i]==0xa5);
        memset(output,0xa5,sizeof(output));
        assert((uint32_t)gxm_texture_pack_linear(&converted,input,converted.source_size-1,output,sizeof(output))==SCE_GXM_ERROR_INVALID_VALUE);
        assert(output[0]==0xa5);
        for(unsigned swizzle=0;swizzle<(channels==1?8:6);++swizzle) {
            inner->swizzle_format=swizzle;
            GxmTextureLayout test;
            assert(!gxm_texture_get_linear_layout(inner,&test));
            for(unsigned c=0;c<4;++c) {
                DkImageSwizzle expected=channels==1?swizzle1[swizzle][c]:swizzle2[swizzle][c];
                if(channels==2 && gamma==1 && expected==DkImageSwizzle_Green)expected=DkImageSwizzle_Alpha;
                assert(test.swizzle[c]==expected);
            }
        }
        ++checks;
    }
    SceGxmTexture texture;
    assert(!sceGxmTextureInitSwizzled(&texture,NULL,SCE_GXM_TEXTURE_FORMAT_L8,32,32,6));
    GxmTextureMipChain before,after;
    assert(!gxm_texture_get_mip_chain((void *)&texture,&before));
    assert(!sceGxmTextureSetGammaMode(&texture,SCE_GXM_TEXTURE_GAMMA_R));
    assert(!gxm_texture_get_mip_chain((void *)&texture,&after));
    assert(before.count==6 && after.count==6 && before.source_size==after.source_size);
    for(unsigned i=0;i<6;++i) {
        assert(before.offsets[i]==after.offsets[i]);
        assert(before.levels[i].source_size==after.levels[i].source_size);
        assert(after.levels[i].gamma_expand==1);
    }
    /* Exact descriptor observed in a rejected game draw. Addresses are never
     * dereferenced here; the decoder must retain its six R8 mip footprints. */
    const uint32_t captured[4]={0x0bea1490,0x00050005,0xbc9b8180,0xd0000000};
    memcpy(&texture,captured,sizeof(texture));
    assert(!gxm_texture_get_mip_chain((void *)&texture,&after));
    assert(after.count==6 && after.source_size==1365);
    assert(after.levels[0].width==32 && after.levels[0].height==32);
    assert(after.levels[0].source_size==1024 && after.levels[0].size==4096);
    assert(after.levels[0].gamma_expand==1 && after.levels[0].swizzle[3]==DkImageSwizzle_One);
    puts("Gamma texture expansion: 20 layout/channel/mode cases, all swizzles, source bounds, guards and six mip footprints passed.");
    assert(checks==20);
}
