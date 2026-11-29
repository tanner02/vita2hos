/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "draw_probe.h"
#include <string.h>

/* Real GPU reads distinguish U16/U32 index width, interior allocation offsets,
 * nonzero vertex numbers, and independently strided streams. Low vertices stay
 * offscreen during the high-index case, so truncation cannot accidentally pass.
 * This does not test mixed-width stream wrapping or guest buffer mutation. */
int probe_index_fetch(SceGxmContext *context, SceGxmRenderTarget *target,
    SceGxmColorSurface *surface, uint32_t *pixels, SceGxmShaderPatcher *patcher,
    SceGxmShaderPatcherId vertex_id, SceGxmFragmentProgram *fragment,
    const SceGxmProgramParameter *position, const SceGxmProgramParameter *uv,
    const SceGxmProgramParameter *matrix, const SceGxmProgramParameter *sampler,
    const ProbeHooks *hooks)
{
    enum { COUNT=65543, PREFIX=16, POSITION_STRIDE=24, UV_STRIDE=12 };
    unsigned char *position_mem=hooks->allocate(PREFIX+COUNT*POSITION_STRIDE+16);
    unsigned char *uv_mem=hooks->allocate(PREFIX+COUNT*UV_STRIDE+16);
    unsigned char *index_mem=hooks->allocate(64);
    uint32_t *texels=hooks->allocate(16*16*4);
    if(!position_mem || !uv_mem || !index_mem || !texels) {
        hooks->record("FAIL index_fetch_allocation\n");return -1;
    }
    const uint32_t palette[4]={0xff0000ff,0xff00ff00,0xffff0000,0xffffffff};
    const unsigned order[6]={0,1,2,2,1,3};
    const float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    const struct { SceGxmIndexFormat format; SceGxmIndexSource source;
        unsigned first; const char *pass; } cases[]={
        {SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_INDEX_SOURCE_INDEX_16BIT,3,"PASS index_fetch_u16_interior\n"},
        {SCE_GXM_INDEX_FORMAT_U32,SCE_GXM_INDEX_SOURCE_INDEX_32BIT,3,"PASS index_fetch_u32_interior\n"},
        {SCE_GXM_INDEX_FORMAT_U32,SCE_GXM_INDEX_SOURCE_INDEX_32BIT,65539,"PASS index_fetch_u32_high\n"},
    };
    SceGxmVertexAttribute attributes[2]={0};
    attributes[0].format=SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attributes[0].componentCount=4;attributes[0].offset=4;
    attributes[0].regIndex=sceGxmProgramParameterGetResourceIndex(position);
    attributes[1].format=SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attributes[1].componentCount=2;attributes[1].offset=4;attributes[1].streamIndex=1;
    attributes[1].regIndex=sceGxmProgramParameterGetResourceIndex(uv);
    SceGxmVertexStream streams[2]={0};
    streams[0].stride=POSITION_STRIDE;streams[1].stride=UV_STRIDE;
    SceGxmVertexProgram *vertex=NULL;
    SceGxmTexture texture;
    int ret=-1,scene_active=0;
#define CHECK(call) do { ret=(call);if(ret) { hooks->record("FAIL index_fetch_api " #call "\n");goto done; } } while(0)
    CHECK(sceGxmTextureInitLinear(&texture,texels,SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR,16,16,1));
    CHECK(sceGxmTextureSetMinFilter(&texture,SCE_GXM_TEXTURE_FILTER_POINT));
    CHECK(sceGxmTextureSetMagFilter(&texture,SCE_GXM_TEXTURE_FILTER_POINT));
    CHECK(sceGxmTextureSetUAddrMode(&texture,SCE_GXM_TEXTURE_ADDR_CLAMP));
    CHECK(sceGxmTextureSetVAddrMode(&texture,SCE_GXM_TEXTURE_ADDR_CLAMP));
    for(unsigned c=0;c<sizeof(cases)/sizeof(cases[0]);++c) {
        hooks->result("index_fetch_case",c);
        memset(position_mem,0xa5,PREFIX+COUNT*POSITION_STRIDE+16);
        memset(uv_mem,0xa5,PREFIX+COUNT*UV_STRIDE+16);
        memset(index_mem,0xff,64);
        for(unsigned i=0;i<COUNT;++i) {
            const float offscreen[4]={-8,-8,0.5f,1};
            memcpy(position_mem+PREFIX+i*POSITION_STRIDE+4,offscreen,sizeof(offscreen));
        }
        for(unsigned i=0;i<4;++i) {
            const float p[4]={(i&1)?1:-1,(i&2)?1:-1,0.5f,1};
            const float t[2]={(i&1)?1:0,(i&2)?1:0};
            memcpy(position_mem+PREFIX+(cases[c].first+i)*POSITION_STRIDE+4,p,sizeof(p));
            memcpy(uv_mem+PREFIX+(cases[c].first+i)*UV_STRIDE+4,t,sizeof(t));
        }
        for(unsigned i=0;i<6;++i) {
            uint32_t index=cases[c].first+order[i];
            if(cases[c].format==SCE_GXM_INDEX_FORMAT_U16) {
                uint16_t small=(uint16_t)index;memcpy(index_mem+PREFIX+i*2,&small,2);
            } else memcpy(index_mem+PREFIX+i*4,&index,4);
        }
        for(unsigned y=0;y<16;++y) for(unsigned x=0;x<16;++x)
            texels[y*16+x]=palette[((y>=8)*2+(x>=8)+c)&3];
        for(unsigned i=0;i<64*64;++i)pixels[i]=0xff332211;
        streams[0].indexSource=streams[1].indexSource=cases[c].source;
        CHECK(sceGxmShaderPatcherCreateVertexProgram(patcher,vertex_id,attributes,2,streams,2,&vertex));
        sceGxmSetVertexProgram(context,vertex);sceGxmSetFragmentProgram(context,fragment);
        CHECK(sceGxmBeginScene(context,0,target,NULL,NULL,NULL,surface,NULL));scene_active=1;
        sceGxmSetViewport(context,32,32,32,-32,0.5f,0.5f);
        sceGxmSetRegionClip(context,SCE_GXM_REGION_CLIP_NONE,0,0,63,63);
        CHECK(sceGxmSetVertexStream(context,0,position_mem+PREFIX));
        CHECK(sceGxmSetVertexStream(context,1,uv_mem+PREFIX));
        CHECK(sceGxmSetFragmentTexture(context,sceGxmProgramParameterGetResourceIndex(sampler),&texture));
        void *uniform;
        CHECK(sceGxmReserveVertexDefaultUniformBuffer(context,&uniform));
        CHECK(sceGxmSetUniformDataF(uniform,matrix,0,16,identity));
        CHECK(sceGxmDraw(context,SCE_GXM_PRIMITIVE_TRIANGLES,cases[c].format,index_mem+PREFIX,6));
        CHECK(sceGxmEndScene(context,NULL,NULL));scene_active=0;sceGxmFinish(context);
        for(unsigned y=0;y<2;++y)for(unsigned x=0;x<2;++x) {
            unsigned pixel=(8+y*48)*64+8+x*48;
            uint32_t expected=palette[((1-y)*2+x+c)&3];
            if(pixels[pixel]!=expected) {
                hooks->result("FAIL index_fetch_pixel",pixel);
                hooks->result("actual",pixels[pixel]);hooks->result("expected",expected);
                ret=-1;goto done;
            }
        }
        CHECK(sceGxmShaderPatcherReleaseVertexProgram(patcher,vertex));vertex=NULL;
        hooks->record(cases[c].pass);
    }
    ret=0;
done:
    if(scene_active) { sceGxmEndScene(context,NULL,NULL);sceGxmFinish(context); }
    if(vertex)sceGxmShaderPatcherReleaseVertexProgram(patcher,vertex);
    return ret;
#undef CHECK
}
