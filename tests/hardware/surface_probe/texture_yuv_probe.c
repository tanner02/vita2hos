/* Original uniform YUV colors; float oracle is independent of CPU conversion. */
#include "draw_probe.h"
#include <string.h>
extern int sceGxmSetYuvProfile(SceGxmContext *,unsigned int,SceGxmYuvProfile);
/* The Vita compiler may narrow a cast to the public four-value enum before
 * calling its stub. Use a full-width declaration of that assembly symbol to
 * exercise malformed register values at the guest boundary. */
extern int raw_yuv_profile(SceGxmContext *,unsigned int,uint32_t) __asm__("sceGxmSetYuvProfile");
static unsigned byte(double value)
{return value<=0?0:value>=255?255:(unsigned)(value+0.5);}
static uint32_t expected(unsigned profile,unsigned color)
{
    double kr=(profile&1)?0.2126:0.299,kb=(profile&1)?0.0722:0.114,kg=1-kr-kb;
    double y=((color?145:81)-(profile>=2?0:16))*(profile>=2?1.0:255.0/219.0);
    double u=((color?54:90)-128)*(profile>=2?1.0:255.0/224.0);
    double v=((color?34:240)-128)*(profile>=2?1.0:255.0/224.0);
    return UINT32_C(0xff000000)|byte(y+2*(1-kr)*v)|
        (byte(y-2*kb*(1-kb)/kg*u-2*kr*(1-kr)/kg*v)<<8)|(byte(y+2*(1-kb)*u)<<16);
}
int probe_texture_yuv(SceGxmContext *context,SceGxmRenderTarget *target,
    SceGxmColorSurface *surface,uint32_t *pixels,SceGxmVertexProgram *vertex,
    SceGxmFragmentProgram *fragment,const SceGxmProgramParameter *matrix,
    const SceGxmProgramParameter *sampler,float vertices[][8],uint16_t *indices,
    const ProbeHooks *hooks)
{
    unsigned char *data=hooks->allocate(4096);if(!data)return -1;
    const float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    for(unsigned i=0;i<3;++i) {
        vertices[i][0]=i==1?3.0f:-1.0f;vertices[i][1]=i==2?3.0f:-1.0f;
        vertices[i][2]=0.5f;vertices[i][3]=1.0f;
        vertices[i][4]=vertices[i][5]=0.5f;vertices[i][6]=vertices[i][7]=0;
        indices[i]=(uint16_t)i;
    }
    sceGxmSetVertexProgram(context,vertex);sceGxmSetFragmentProgram(context,fragment);
    sceGxmSetCullMode(context,SCE_GXM_CULL_NONE);sceGxmSetTwoSidedEnable(context,SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontFragmentProgramEnable(context,SCE_GXM_FRAGMENT_PROGRAM_ENABLED);
    int active=0,ret=-1;unsigned count=0;
#define CHECK(call) do {int result=(call);if(result){hooks->record("FAIL texture_yuv_api\n");hooks->result(#call,result);goto done;}}while(0)
#define REQUIRE(condition) do{if(!(condition)){hooks->record("FAIL texture_yuv_contract\n");hooks->record(#condition "\n");goto done;}}while(0)
    REQUIRE((uint32_t)sceGxmSetYuvProfile(NULL,0,0)==SCE_GXM_ERROR_INVALID_POINTER);
    REQUIRE((uint32_t)sceGxmSetYuvProfile(context,2,0)==SCE_GXM_ERROR_INVALID_VALUE);
    REQUIRE((uint32_t)sceGxmSetYuvProfile(context,0,4)==SCE_GXM_ERROR_INVALID_VALUE);
    REQUIRE((uint32_t)raw_yuv_profile(context,0,0x100)==SCE_GXM_ERROR_INVALID_VALUE);
    REQUIRE((uint32_t)raw_yuv_profile(context,0,UINT32_MAX)==SCE_GXM_ERROR_INVALID_VALUE);
    /* First two draws use the untouched context defaults, slots 0 and 1. */
    for(unsigned test=0;test<130;++test) {
        unsigned c=test<2?test*2:(test-2)/16,profile=test<2?test:((test-2)/4)%4;
        unsigned planar=test<2?0:c/4,mode=test<2?test*2:c%4;
        unsigned strided=test<2?0:((test-2)/2)%2,color=test<2?0:(test-2)%2;
        /* 8 formats x 4 profiles x 2 layouts x 2 source mutations = 128. */
        /* Stride64 equals the RGBA destination pitch: conversion must still
         * stage instead of interpreting the original YUV as native RGBA. */
        unsigned pitch=strided?64:16,chroma=pitch*7,cp=pitch/2;
        memset(data,0xa5,4096);
        for(unsigned y=0;y<7;++y)memset(data+y*pitch,color?145:81,9);
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<5;++x) {
            static const unsigned vu_bytes[2][4]={{1,0,1,0},{0,1,0,1}};
            unsigned u=color?54:90,v=color?34:240,vu=vu_bytes[planar][mode];
            if(planar) {data[chroma+(vu?cp*4:0)+y*cp+x]=(unsigned char)u;data[chroma+(vu?0:cp*4)+y*cp+x]=(unsigned char)v;}
            else {data[chroma+y*pitch+x*2+vu]=(unsigned char)u;data[chroma+y*pitch+x*2+!vu]=(unsigned char)v;}
        }
        if(test>=2)CHECK(sceGxmSetYuvProfile(context,mode>>1,(SceGxmYuvProfile)profile));
        SceGxmTexture texture;SceGxmTextureFormat format=(planar?SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P3:SCE_GXM_TEXTURE_BASE_FORMAT_YUV420P2)|(mode<<12);
        if(strided)CHECK(sceGxmTextureInitLinearStrided(&texture,data,format,9,7,pitch));
        else CHECK(sceGxmTextureInitLinear(&texture,data,format,9,7,color?0:1));
        if(strided)REQUIRE((uint32_t)sceGxmTextureSetMinFilter(&texture,SCE_GXM_TEXTURE_FILTER_POINT)==SCE_GXM_ERROR_UNSUPPORTED);
        else CHECK(sceGxmTextureSetMinFilter(&texture,SCE_GXM_TEXTURE_FILTER_POINT));
        CHECK(sceGxmTextureSetMagFilter(&texture,SCE_GXM_TEXTURE_FILTER_POINT));
        for(unsigned i=0;i<4096;++i)pixels[i]=0;
        CHECK(sceGxmBeginScene(context,0,target,NULL,NULL,NULL,surface,NULL));active=1;
        REQUIRE((uint32_t)sceGxmSetYuvProfile(context,mode>>1,(SceGxmYuvProfile)((profile+1)&3))==SCE_GXM_ERROR_WITHIN_SCENE);
        sceGxmSetViewport(context,32,32,32,-32,0.5f,0.5f);
        sceGxmSetRegionClip(context,SCE_GXM_REGION_CLIP_NONE,0,0,63,63);
        CHECK(sceGxmSetVertexStream(context,0,vertices));
        CHECK(sceGxmSetFragmentTexture(context,sceGxmProgramParameterGetResourceIndex(sampler),&texture));
        void *uniform;CHECK(sceGxmReserveVertexDefaultUniformBuffer(context,&uniform));
        CHECK(sceGxmSetUniformDataF(uniform,matrix,0,16,identity));
        CHECK(sceGxmDraw(context,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,indices,3));
        CHECK(sceGxmEndScene(context,NULL,NULL));active=0;sceGxmFinish(context);
        uint32_t wanted=expected(profile,color);
        for(unsigned y=16;y<=48;y+=16)for(unsigned x=16;x<=48;x+=16)for(unsigned channel=0;channel<4;++channel) {
            int delta=(int)((pixels[y*64+x]>>(channel*8))&255)-(int)((wanted>>(channel*8))&255);
            if(delta < -1 || delta>1) {hooks->result("texture_yuv_case",test);hooks->result("actual",pixels[y*64+x]);hooks->result("expected",wanted);REQUIRE(0);}
        }
        hooks->result("texture_yuv_case",test);hooks->record("PASS texture_yuv_pixels\n");++count;
    }
    REQUIRE(count==130);ret=0;hooks->record("PASS texture_yuv_profiles_and_lifetimes\n");
done:
    if(active){sceGxmEndScene(context,NULL,NULL);sceGxmFinish(context);}
    sceGxmSetYuvProfile(context,0,SCE_GXM_YUV_PROFILE_BT601_STANDARD);
    sceGxmSetYuvProfile(context,1,SCE_GXM_YUV_PROFILE_BT709_STANDARD);
    return ret;
#undef CHECK
#undef REQUIRE
}
