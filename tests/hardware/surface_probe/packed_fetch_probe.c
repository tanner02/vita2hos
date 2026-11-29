/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "draw_probe.h"
#include <string.h>

static uint32_t word(const unsigned char *p)
{ uint32_t value;memcpy(&value,p,sizeof(value));return value; }

/* The pinned GXP's position declaration is F32 with one array element.
 * Register-input metadata variants preserve its original byte/PA footprint:
 * F16/U16 use two array elements and U8/S8 use four. Instructions still read
 * the same float register bits. Only the position input declaration and its
 * untyped-PA flag change; output varyings and USSE instructions are untouched.
 * This tests packed fetch/reassembly, not arithmetic on F16/U8 shader values. */
int probe_packed_fetch(SceGxmContext *context,SceGxmRenderTarget *target,
    SceGxmColorSurface *surface,uint32_t *pixels,SceGxmShaderPatcher *patcher,
    const SceGxmProgram *source,SceGxmFragmentProgram *fragment,
    const SceGxmProgramParameter *sampler,const ProbeHooks *hooks)
{
    const struct {SceGxmParameterType type;unsigned array;SceGxmAttributeFormat format;
        const char *pass;} cases[]={
        {SCE_GXM_PARAMETER_TYPE_F32,1,SCE_GXM_ATTRIBUTE_FORMAT_F32,"PASS packed_fetch_f32_typed\n"},
        {SCE_GXM_PARAMETER_TYPE_F32,1,SCE_GXM_ATTRIBUTE_FORMAT_UNTYPED,"PASS packed_fetch_f32_register\n"},
        {SCE_GXM_PARAMETER_TYPE_F16,2,SCE_GXM_ATTRIBUTE_FORMAT_F16,"PASS packed_fetch_f16_register\n"},
        {SCE_GXM_PARAMETER_TYPE_U16,2,SCE_GXM_ATTRIBUTE_FORMAT_U16,"PASS packed_fetch_u16_register\n"},
        {SCE_GXM_PARAMETER_TYPE_U8,4,SCE_GXM_ATTRIBUTE_FORMAT_U8,"PASS packed_fetch_u8_register\n"},
        {SCE_GXM_PARAMETER_TYPE_S8,4,SCE_GXM_ATTRIBUTE_FORMAT_S8N,"PASS packed_fetch_s8_register\n"},
    };
    unsigned size=sceGxmProgramGetSize(source);
    if(size<64 || size>4096)return -1;
    unsigned aligned_size=(size+3)&~3U;
    unsigned char *program=hooks->allocate(aligned_size+4*24+4*12+6*2+16*16*4);
    if(!program)return -1;
    unsigned char *positions=program+aligned_size;
    unsigned char *coords=positions+4*24;
    uint16_t *indices=(uint16_t *)(coords+4*12);
    uint32_t *texels=(uint32_t *)(indices+6);
    const uint16_t quad[6]={0,1,2,2,1,3};memcpy(indices,quad,sizeof(quad));
    memset(positions,0xa5,4*24);memset(coords,0xa5,4*12);
    for(unsigned i=0;i<4;++i) {
        const float p[4]={(i&1)?1:-1,(i&2)?1:-1,0.5f,1};
        const float uv[2]={(i&1)?1:0,(i&2)?1:0};
        memcpy(positions+i*24+4,p,sizeof(p));memcpy(coords+i*12+4,uv,sizeof(uv));
    }
    const uint32_t palette[4]={0xff0000ff,0xff00ff00,0xffff0000,0xffffffff};
    const float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    int ret=-1,active=0;
    SceGxmShaderPatcherId id=NULL;
    SceGxmVertexProgram *vertex=NULL;
#define CHECK(call) do{int error=(call);if(error){hooks->record("FAIL packed_fetch_api " #call "\n");hooks->result("error",error);goto done;}}while(0)
#define REQUIRE(test) do{if(!(test)){hooks->record("FAIL packed_fetch_contract " #test "\n");goto done;}}while(0)
    for(unsigned c=0;c<sizeof(cases)/sizeof(cases[0]);++c) {
        hooks->result("packed_fetch_case",c);
        memcpy(program,source,size);
        const SceGxmProgram *copy=(const SceGxmProgram *)program;
        const SceGxmProgramParameter *position=sceGxmProgramFindParameterByName(copy,"aPosition");
        const SceGxmProgramParameter *uv=sceGxmProgramFindParameterByName(copy,"aTexcoord");
        const SceGxmProgramParameter *matrix=sceGxmProgramFindParameterByName(copy,"wvp");
        REQUIRE(position && uv && matrix);
        REQUIRE(sceGxmProgramParameterGetType(position)==SCE_GXM_PARAMETER_TYPE_F32);
        REQUIRE(sceGxmProgramParameterGetArraySize(position)==1);
        unsigned components=sceGxmProgramParameterGetComponentCount(position);
        unsigned reg=sceGxmProgramParameterGetResourceIndex(position);
        REQUIRE(components>=1 && components<=4 && reg<64);
        /* Header field44 is the relative vertex-varyings offset; its second
         * uint64 is untyped_pa_regs, per the pinned gxm/types.h declaration. */
        unsigned relative=word(program+44);
        REQUIRE(relative<=size-60);
        unsigned varying=44+relative;
        uint64_t mask;memcpy(&mask,program+varying+8,8);
        if(c)mask|=UINT64_C(1)<<reg;else mask&=~(UINT64_C(1)<<reg);
        memcpy(program+varying+8,&mask,8);
        unsigned char *parameter=(unsigned char *)(uintptr_t)position;
        REQUIRE((uintptr_t)parameter>=(uintptr_t)program &&
                (uintptr_t)parameter-(uintptr_t)program<=size-16);
        parameter[4]=(parameter[4]&15)|((unsigned)cases[c].type<<4);
        uint32_t arrays=cases[c].array;memcpy(parameter+8,&arrays,4);
        REQUIRE(sceGxmProgramParameterGetType(position)==cases[c].type);
        REQUIRE(sceGxmProgramParameterGetArraySize(position)==cases[c].array);
        SceGxmVertexAttribute attributes[2]={0};
        attributes[0].format=cases[c].format;attributes[0].componentCount=components;
        attributes[0].regIndex=reg;attributes[0].offset=4;
        attributes[1].format=SCE_GXM_ATTRIBUTE_FORMAT_F32;attributes[1].componentCount=2;
        attributes[1].regIndex=sceGxmProgramParameterGetResourceIndex(uv);
        attributes[1].offset=4;attributes[1].streamIndex=1;
        SceGxmVertexStream streams[2]={0};streams[0].stride=24;streams[1].stride=12;
        streams[0].indexSource=streams[1].indexSource=SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
        for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x)
            texels[y*16+x]=palette[((y>=8)*2+(x>=8)+c)&3];
        SceGxmTexture texture;
        CHECK(sceGxmTextureInitLinear(&texture,texels,SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR,16,16,1));
        CHECK(sceGxmTextureSetMinFilter(&texture,SCE_GXM_TEXTURE_FILTER_POINT));
        CHECK(sceGxmTextureSetMagFilter(&texture,SCE_GXM_TEXTURE_FILTER_POINT));
        CHECK(sceGxmTextureSetUAddrMode(&texture,SCE_GXM_TEXTURE_ADDR_CLAMP));
        CHECK(sceGxmTextureSetVAddrMode(&texture,SCE_GXM_TEXTURE_ADDR_CLAMP));
        CHECK(sceGxmShaderPatcherRegisterProgram(patcher,copy,&id));
        CHECK(sceGxmShaderPatcherCreateVertexProgram(patcher,id,attributes,2,streams,2,&vertex));
        sceGxmSetVertexProgram(context,vertex);sceGxmSetFragmentProgram(context,fragment);
        for(unsigned i=0;i<64*64;++i)pixels[i]=0xff332211;
        CHECK(sceGxmBeginScene(context,0,target,NULL,NULL,NULL,surface,NULL));active=1;
        sceGxmSetViewport(context,32,32,32,-32,0.5f,0.5f);
        sceGxmSetRegionClip(context,SCE_GXM_REGION_CLIP_NONE,0,0,63,63);
        CHECK(sceGxmSetVertexStream(context,0,positions));CHECK(sceGxmSetVertexStream(context,1,coords));
        CHECK(sceGxmSetFragmentTexture(context,sceGxmProgramParameterGetResourceIndex(sampler),&texture));
        void *uniform;CHECK(sceGxmReserveVertexDefaultUniformBuffer(context,&uniform));
        CHECK(sceGxmSetUniformDataF(uniform,matrix,0,16,identity));
        CHECK(sceGxmDraw(context,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,indices,6));
        CHECK(sceGxmEndScene(context,NULL,NULL));active=0;sceGxmFinish(context);
        for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x) {
            unsigned pixel=(8+y*48)*64+8+x*48;
            uint32_t expected=palette[((1-y)*2+x+c)&3];
            if(pixels[pixel]!=expected) {hooks->result("FAIL packed_fetch_pixel",pixel);
                hooks->result("actual",pixels[pixel]);hooks->result("expected",expected);goto done;}
        }
        CHECK(sceGxmShaderPatcherReleaseVertexProgram(patcher,vertex));vertex=NULL;
        CHECK(sceGxmShaderPatcherUnregisterProgram(patcher,id));id=NULL;
        hooks->record(cases[c].pass);
    }
    ret=0;
done:
    if(active){sceGxmEndScene(context,NULL,NULL);sceGxmFinish(context);}
    if(vertex)sceGxmShaderPatcherReleaseVertexProgram(patcher,vertex);
    if(id)sceGxmShaderPatcherUnregisterProgram(patcher,id);
    return ret;
#undef CHECK
#undef REQUIRE
}
