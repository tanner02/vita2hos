/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "draw_probe.h"
#include <string.h>

int probe_texture_gamma(SceGxmContext *context,SceGxmRenderTarget *target,
    SceGxmColorSurface *surface,uint32_t *pixels,SceGxmVertexProgram *vertex,
    SceGxmFragmentProgram *fragment,const SceGxmProgramParameter *matrix,
    const SceGxmProgramParameter *sampler,float vertices[][8],uint16_t *indices,
    const ProbeHooks *hooks)
{
    unsigned char *data=hooks->allocate(4096);
    if(!data)return -1;
    const float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    for(unsigned i=0;i<3;++i) {
        vertices[i][0]=i==1?3.0f:-1.0f;vertices[i][1]=i==2?3.0f:-1.0f;
        vertices[i][2]=0.5f;vertices[i][3]=1;
        vertices[i][4]=vertices[i][5]=0.5f;vertices[i][6]=vertices[i][7]=0;
        indices[i]=(uint16_t)i;
    }
    sceGxmSetVertexProgram(context,vertex);sceGxmSetFragmentProgram(context,fragment);
    sceGxmSetCullMode(context,SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context,SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontFragmentProgramEnable(context,SCE_GXM_FRAGMENT_PROGRAM_ENABLED);
    int ret=-1,active=0;
#define CHECK(call) do {int error=(call);if(error) {hooks->record("FAIL texture_gamma_api " #call "\n");hooks->result("error",error);goto done;}}while(0)
    for(unsigned test=0;test<26;++test) {
        unsigned channels=test<20?1+test/10:(test>=23?2:1);
        unsigned kind=test<20?(test%10)/2:0;
        unsigned gamma=test<20?((test&1)?3:1):(test==23?3:1);
        SceGxmTextureFormat format=channels==1?SCE_GXM_TEXTURE_FORMAT_L8:SCE_GXM_TEXTURE_FORMAT_U8U8_00GR;
        if(test==20)format=SCE_GXM_TEXTURE_FORMAT_U8_RRRR;
        if(test==21)format=SCE_GXM_TEXTURE_FORMAT_U8_R000;
        if(test==25)format=SCE_GXM_TEXTURE_FORMAT_U8U8_GR;
        /* Uniform encoded R=128, G=64. IEC sRGB decoding gives UNORM8 55,
         * 13 respectively. R-only gamma must leave the G byte at 64. */
        for(unsigned i=0;i<4096;++i)data[i]=(channels==2 && (i&1))?64:128;
        if(test>=22 && test<=24)for(unsigned y=0;y<8;++y)for(unsigned x=0;x<8;++x) {
            data[(y*8+x)*channels]=x<4?0:255;
            if(channels==2)data[(y*8+x)*2+1]=x<4?64:128;
        }
        SceGxmTexture texture;
        if(kind==0)CHECK(sceGxmTextureInitLinear(&texture,data,format,8,8,1));
        else if(kind==1)CHECK(sceGxmTextureInitLinearStrided(&texture,data,format,8,8,32));
        else if(kind==2)CHECK(sceGxmTextureInitSwizzled(&texture,data,format,8,8,1));
        else if(kind==3)CHECK(sceGxmTextureInitSwizzledArbitrary(&texture,data,format,7,5,1));
        else CHECK(sceGxmTextureInitTiled(&texture,data,format,8,8,1));
        CHECK(sceGxmTextureSetGammaMode(&texture,(SceGxmTextureGammaMode)(gamma<<27)));
        SceGxmTextureFilter filter=test>=22 && test<=24?SCE_GXM_TEXTURE_FILTER_LINEAR:SCE_GXM_TEXTURE_FILTER_POINT;
        if(kind!=1)CHECK(sceGxmTextureSetMinFilter(&texture,filter));
        CHECK(sceGxmTextureSetMagFilter(&texture,filter));
        CHECK(sceGxmTextureSetUAddrMode(&texture,SCE_GXM_TEXTURE_ADDR_CLAMP));
        CHECK(sceGxmTextureSetVAddrMode(&texture,SCE_GXM_TEXTURE_ADDR_CLAMP));
        for(unsigned i=0;i<64*64;++i)pixels[i]=0xff332211;
        hooks->result("texture_gamma_case",test);
        CHECK(sceGxmBeginScene(context,0,target,NULL,NULL,NULL,surface,NULL));active=1;
        sceGxmSetViewport(context,32,32,32,-32,0.5f,0.5f);
        sceGxmSetRegionClip(context,SCE_GXM_REGION_CLIP_NONE,0,0,63,63);
        CHECK(sceGxmSetVertexStream(context,0,vertices));
        CHECK(sceGxmSetFragmentTexture(context,sceGxmProgramParameterGetResourceIndex(sampler),&texture));
        void *uniform;
        CHECK(sceGxmReserveVertexDefaultUniformBuffer(context,&uniform));
        CHECK(sceGxmSetUniformDataF(uniform,matrix,0,16,identity));
        CHECK(sceGxmDraw(context,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,indices,3));
        CHECK(sceGxmEndScene(context,NULL,NULL));active=0;sceGxmFinish(context);
        /* 00GR explicitly supplies zero alpha; GR supplies one alpha. */
        uint32_t expected=channels==1?0xff373737:0x00000037|((gamma==1?64U:13U)<<8);
        if(test==20)expected=0x37373737;
        if(test==21)expected=0x37000000;
        /* At the center boundary, filtering decoded black/white gives 128;
         * gamma applied after filtering would give 55. For G, decoded
         * 64/128 averages to 34, while an unchanged G averages to 96. */
        if(test==22)expected=0xff808080;
        if(test==23)expected=0x00002280;
        if(test==24)expected=0x00006080;
        if(test==25)expected=0xff004037;
        for(unsigned y=16;y<=48;y+=16)for(unsigned x=16;x<=48;x+=16) {
            uint32_t actual=pixels[y*64+x];
            for(unsigned c=0;c<4;++c) {
                int delta=(int)((actual>>(c*8))&255)-(int)((expected>>(c*8))&255);
                if(delta < -1 || delta > 1) {
                    hooks->result("FAIL texture_gamma_pixel",y*64+x);
                    hooks->result("actual",actual);hooks->result("expected",expected);goto done;
                }
            }
        }
        hooks->record("PASS texture_gamma_pixels\n");
    }
    ret=0;
done:
    if(active) {sceGxmEndScene(context,NULL,NULL);sceGxmFinish(context);}
    return ret;
#undef CHECK
}
