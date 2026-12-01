/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "draw_probe.h"
#include <string.h>

static uint32_t pattern(unsigned pixel)
{
    unsigned x=pixel%64,y=pixel/64;
    return UINT32_C(0x40000000)|((y+1)<<16)|((x+1)<<8)|((x+2*y)%127+1);
}

/* Owned backend fixture, NOT a claim of valid/equivalent Vita USSE. The pinned
 * clear_f derivative keeps secondary code and all metadata, enables native
 * previous color (flags +20), and removes primary instructions (count +60).
 * The pinned converter emits previous-color load -> output for this derivative.
 * Passthrough must preserve the initial pixel; ADD ONE/ONE must double it per
 * covered primitive, including primitives within one draw and instances.
 * Hook allocations are uncached GPU-mapped memory owned/freed by the caller.
 */
int probe_framebuffer_read(SceGxmContext *context,SceGxmRenderTarget *target,
    SceGxmColorSurface *surface,uint32_t *pixels,SceGxmShaderPatcher *patcher,
    const SceGxmProgram *vertex_source,const SceGxmProgram *fragment_source,
    const ProbeHooks *hooks)
{
    /* Observe the CPU mode inherited by native translation calls. Packed F16
     * constants can be subnormal F32 bit carriers; promoting one to double
     * under FZ loses those bits. Restore the complete caller environment. */
    uint32_t fp_before,fp_after,ieee;
    uint64_t inherited_bits,ieee_bits;
    volatile uint32_t carrier=0x00003267;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(fp_before));
    uint32_t carrier_word=carrier;float value;memcpy(&value,&carrier_word,4);
    volatile double inherited=(double)value;
    memcpy(&inherited_bits,(const void *)&inherited,8);
    ieee=fp_before & ~(1U<<24);
    __asm__ volatile("vmsr fpscr, %0" :: "r"(ieee) : "memory");
    carrier_word=carrier;memcpy(&value,&carrier_word,4);
    volatile double preserved=(double)value;
    memcpy(&ieee_bits,(const void *)&preserved,8);
    __asm__ volatile("vmsr fpscr, %0" :: "r"(fp_before) : "memory");
    __asm__ volatile("vmrs %0, fpscr" : "=r"(fp_after));
    hooks->result("framebuffer_guest_fpscr",(int)fp_before);
    hooks->result("framebuffer_promote_inherited_lo",(int)inherited_bits);
    hooks->result("framebuffer_promote_inherited_hi",(int)(inherited_bits>>32));
    hooks->result("framebuffer_promote_ieee_lo",(int)ieee_bits);
    hooks->result("framebuffer_promote_ieee_hi",(int)(ieee_bits>>32));
    hooks->result("framebuffer_guest_fpscr_restored",(int)fp_after);
    if(fp_after!=fp_before) {hooks->record("FAIL framebuffer_cpu_environment\n");return -1;}
    enum { FULL=0, PARTIAL=1, SPLIT=2, INSTANCED=3, PRESSURE=4, PATTERN=5 };
    const struct {
        const char *name; SceGxmPrimitiveType primitive; SceGxmIndexFormat format;
        SceGxmCullMode cull; unsigned geometry,count,mode,blend; uint32_t inside;
    } cases[]={
        {"passthrough",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,FULL,3,0,0,0x100c0804},
        {"list2_u16",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,FULL,6,0,1,0x40302010},
        {"list2_u32",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U32,SCE_GXM_CULL_NONE,FULL,6,0,1,0x40302010},
        {"split2_u16",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,FULL,3,SPLIT,1,0x40302010},
        {"split2_u32",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U32,SCE_GXM_CULL_NONE,FULL,3,SPLIT,1,0x40302010},
        {"partial_list2",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,PARTIAL,6,0,1,0x40302010},
        {"partial_list4",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,PARTIAL,12,0,1,0xffc08040},
        {"strip2",SCE_GXM_PRIMITIVE_TRIANGLE_STRIP,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,PARTIAL,4,0,1,0x40302010},
        {"strip_cw",SCE_GXM_PRIMITIVE_TRIANGLE_STRIP,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_CW,PARTIAL,4,0,1,0x20181008},
        {"strip_ccw",SCE_GXM_PRIMITIVE_TRIANGLE_STRIP,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_CCW,PARTIAL,4,0,1,0x20181008},
        {"fan2",SCE_GXM_PRIMITIVE_TRIANGLE_FAN,SCE_GXM_INDEX_FORMAT_U32,SCE_GXM_CULL_NONE,PARTIAL,4,0,1,0x40302010},
        {"fan_cw",SCE_GXM_PRIMITIVE_TRIANGLE_FAN,SCE_GXM_INDEX_FORMAT_U32,SCE_GXM_CULL_CW,PARTIAL,4,0,1,0x20181008},
        {"fan_ccw",SCE_GXM_PRIMITIVE_TRIANGLE_FAN,SCE_GXM_INDEX_FORMAT_U32,SCE_GXM_CULL_CCW,PARTIAL,4,0,1,0x20181008},
        {"instance2",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,FULL,6,INSTANCED,1,0x40302010},
        {"passthrough256",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,FULL,3,PRESSURE,0,0x100c0804},
        {"pattern_passthrough",SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,SCE_GXM_CULL_NONE,FULL,3,PATTERN,0,0},
    };
    const float identity[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    const float secondary_color[4]={1,0,1,1};
    const float xy[6][2]={{-1,-1},{3,-1},{-1,3},
        {-0.75f,-0.75f},{0.75f,-0.75f},{-0.75f,0.75f}};
    const unsigned samples[2][4]={{8*64+8,8*64+56,56*64+8,56*64+56},
        {40*64+16,48*64+24,16*64+48,4*64+4}};
    unsigned size=sceGxmProgramGetSize(fragment_source);
    if(size<64 || size>4096) {hooks->record("FAIL framebuffer_read_size\n");return -1;}
    unsigned aligned=(size+3)&~3U;
    unsigned char *program=hooks->allocate(aligned+6*24+6*12+12*2+12*4);
    if(!program) {hooks->record("FAIL framebuffer_read_allocation\n");return -1;}
    unsigned char *positions=program+aligned,*coords=positions+6*24;
    uint16_t *indices16=(uint16_t *)(coords+6*12);
    uint32_t *indices32=(uint32_t *)(indices16+12);
    memcpy(program,fragment_source,size);
    uint32_t flags,count=0;memcpy(&flags,program+20,4);flags|=0xc0;
    memcpy(program+20,&flags,4);memcpy(program+60,&count,4);
    memset(positions,0,6*24+6*12);
    for(unsigned i=0;i<6;++i) {
        const float p[4]={xy[i][0],xy[i][1],0.5f,1};
        memcpy(positions+i*24+4,p,sizeof(p));
    }
    int ret=-1,active=0;
    SceGxmShaderPatcherId vertex_id=NULL,fragment_id=NULL;
    SceGxmVertexProgram *vertex=NULL;
    SceGxmFragmentProgram *fragments[2]={NULL,NULL};
#define CHECK(call) do{int error=(call);if(error){hooks->record("FAIL framebuffer_read_api " #call "\n");hooks->result("error",error);goto done;}}while(0)
#define REQUIRE(test) do{if(!(test)){hooks->record("FAIL framebuffer_read_contract " #test "\n");goto done;}}while(0)
    const SceGxmProgramParameter *position=sceGxmProgramFindParameterByName(vertex_source,"aPosition");
    const SceGxmProgramParameter *uv=sceGxmProgramFindParameterByName(vertex_source,"aTexcoord");
    const SceGxmProgramParameter *matrix=sceGxmProgramFindParameterByName(vertex_source,"wvp");
    const SceGxmProgramParameter *clear_color=sceGxmProgramFindParameterByName(fragment_source,"uClearColor");
    REQUIRE(position && uv && matrix && clear_color);
    /* Input bytes are preserved: only the owned derivative is registered. */
    for(unsigned i=0;i<size;++i)
        if(!((i>=20 && i<24)||(i>=60 && i<64)))
            REQUIRE(program[i]==((const unsigned char *)fragment_source)[i]);
    CHECK(sceGxmShaderPatcherRegisterProgram(patcher,vertex_source,&vertex_id));
    CHECK(sceGxmShaderPatcherRegisterProgram(patcher,(const SceGxmProgram *)program,&fragment_id));
    SceGxmBlendInfo blend={0};blend.colorMask=SCE_GXM_COLOR_MASK_ALL;
    blend.colorFunc=blend.alphaFunc=SCE_GXM_BLEND_FUNC_NONE;
    CHECK(sceGxmShaderPatcherCreateFragmentProgram(patcher,fragment_id,
        SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,&blend,vertex_source,&fragments[0]));
    blend.colorFunc=blend.alphaFunc=SCE_GXM_BLEND_FUNC_ADD;
    blend.colorSrc=blend.colorDst=blend.alphaSrc=blend.alphaDst=SCE_GXM_BLEND_FACTOR_ONE;
    CHECK(sceGxmShaderPatcherCreateFragmentProgram(patcher,fragment_id,
        SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,&blend,vertex_source,&fragments[1]));
    SceGxmVertexAttribute attributes[2]={0};
    attributes[0].format=attributes[1].format=SCE_GXM_ATTRIBUTE_FORMAT_F32;
    attributes[0].componentCount=4;attributes[1].componentCount=2;
    attributes[0].offset=attributes[1].offset=4;attributes[1].streamIndex=1;
    attributes[0].regIndex=sceGxmProgramParameterGetResourceIndex(position);
    attributes[1].regIndex=sceGxmProgramParameterGetResourceIndex(uv);
    SceGxmVertexStream streams[2]={0};streams[0].stride=24;streams[1].stride=12;
    for(unsigned c=0;c<sizeof(cases)/sizeof(cases[0]);++c) {
        hooks->result("framebuffer_read_case",c);
        hooks->record("RUN framebuffer_read_");hooks->record(cases[c].name);hooks->record("\n");
        unsigned base=cases[c].geometry==PARTIAL ? 3 : 0;
        for(unsigned i=0;i<12;++i) {
            unsigned index=base+i%3;
            /* Strip [A B C A] alternates primitive winding, fan [A B C B]
             * explicitly reverses it. Both cover exactly the same triangle
             * twice; either cull mode must retain exactly one primitive. */
            if(i==3 && cases[c].primitive==SCE_GXM_PRIMITIVE_TRIANGLE_FAN)index=base+1;
            indices16[i]=(uint16_t)index;indices32[i]=index;
        }
        streams[0].indexSource=streams[1].indexSource=cases[c].format==SCE_GXM_INDEX_FORMAT_U16 ?
            SCE_GXM_INDEX_SOURCE_INDEX_16BIT : SCE_GXM_INDEX_SOURCE_INDEX_32BIT;
        CHECK(sceGxmShaderPatcherCreateVertexProgram(patcher,vertex_id,attributes,2,streams,2,&vertex));
        sceGxmSetVertexProgram(context,vertex);sceGxmSetFragmentProgram(context,fragments[cases[c].blend]);
        sceGxmSetCullMode(context,cases[c].cull);
        sceGxmSetTwoSidedEnable(context,SCE_GXM_TWO_SIDED_DISABLED);
        sceGxmSetFrontFragmentProgramEnable(context,SCE_GXM_FRAGMENT_PROGRAM_ENABLED);
        for(unsigned i=0;i<64*64;++i)pixels[i]=cases[c].mode==PATTERN ? pattern(i) : UINT32_C(0x100c0804);
        CHECK(sceGxmBeginScene(context,0,target,NULL,NULL,NULL,surface,NULL));active=1;
        sceGxmSetViewport(context,32,32,32,-32,0.5f,0.5f);
        sceGxmSetRegionClip(context,SCE_GXM_REGION_CLIP_NONE,0,0,63,63);
        CHECK(sceGxmSetVertexStream(context,0,positions));CHECK(sceGxmSetVertexStream(context,1,coords));
        void *uniform;CHECK(sceGxmReserveVertexDefaultUniformBuffer(context,&uniform));
        CHECK(sceGxmSetUniformDataF(uniform,matrix,0,16,identity));
        /* Secondary code/layout remain in the owned clear_f derivative. Keep
         * its inputs initialized even though primary output is previous color.
         * This buffer remains valid for every draw in this scene. */
        CHECK(sceGxmReserveFragmentDefaultUniformBuffer(context,&uniform));
        CHECK(sceGxmSetUniformDataF(uniform,clear_color,0,4,secondary_color));
        const void *indices=cases[c].format==SCE_GXM_INDEX_FORMAT_U16 ? (const void *)indices16 : (const void *)indices32;
        if(cases[c].mode==INSTANCED) {
            /* Public API count=6, wrap=3 means two instances of 3 indices. */
            CHECK(sceGxmDrawInstanced(context,cases[c].primitive,cases[c].format,indices,6,3));
        } else {
            CHECK(sceGxmDraw(context,cases[c].primitive,cases[c].format,indices,cases[c].count));
            unsigned repeats=cases[c].mode==PRESSURE ? 256 : cases[c].mode==SPLIT ? 2 : 1;
            for(unsigned draw=1;draw<repeats;++draw)
                CHECK(sceGxmDraw(context,cases[c].primitive,cases[c].format,indices,cases[c].count));
        }
        CHECK(sceGxmEndScene(context,NULL,NULL));active=0;sceGxmFinish(context);
        for(unsigned s=0;s<4;++s) {
            unsigned pixel=samples[cases[c].geometry][s];
            uint32_t expected=cases[c].geometry==PARTIAL && s>=2 ? UINT32_C(0x100c0804) : cases[c].inside;
            if(cases[c].mode==PATTERN)expected=pattern(pixel);
            hooks->result("framebuffer_read_pixel",pixel);
            hooks->result("actual",(int)pixels[pixel]);hooks->result("expected",(int)expected);
            if(pixels[pixel]!=expected) {hooks->record("FAIL framebuffer_read_pixel\n");goto done;}
        }
        CHECK(sceGxmShaderPatcherReleaseVertexProgram(patcher,vertex));vertex=NULL;
        hooks->record("PASS framebuffer_read_");hooks->record(cases[c].name);hooks->record("\n");
    }
    /* A triangle rendered as points/lines can overlap itself at one pixel.
     * Verify that the single-primitive fallback refuses these modes before
     * submitting a draw, and that EndScene preserves the original pixels. */
    CHECK(sceGxmShaderPatcherCreateVertexProgram(patcher,vertex_id,attributes,2,streams,2,&vertex));
    sceGxmSetVertexProgram(context,vertex);sceGxmSetFragmentProgram(context,fragments[0]);
    const SceGxmPolygonMode modes[]={SCE_GXM_POLYGON_MODE_TRIANGLE_POINT,
                                     SCE_GXM_POLYGON_MODE_TRIANGLE_LINE};
    const char *mode_names[]={"point","line"};
    for(unsigned m=0;m<2;++m) {
        hooks->record("RUN framebuffer_mode_");hooks->record(mode_names[m]);hooks->record("\n");
        for(unsigned i=0;i<64*64;++i)pixels[i]=UINT32_C(0x100c0804);
        CHECK(sceGxmBeginScene(context,0,target,NULL,NULL,NULL,surface,NULL));active=1;
        sceGxmSetFrontPolygonMode(context,modes[m]);
        int error=sceGxmDraw(context,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,indices16,3);
        hooks->result("framebuffer_mode_result",error);
        REQUIRE((uint32_t)error==(uint32_t)SCE_GXM_ERROR_UNSUPPORTED);
        sceGxmSetFrontPolygonMode(context,SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
        CHECK(sceGxmEndScene(context,NULL,NULL));active=0;sceGxmFinish(context);
        for(unsigned s=0;s<4;++s) {
            unsigned pixel=samples[FULL][s];
            hooks->result("framebuffer_mode_pixel",pixel);
            hooks->result("actual",(int)pixels[pixel]);hooks->result("expected",0x100c0804);
            REQUIRE(pixels[pixel]==UINT32_C(0x100c0804));
        }
        hooks->record("PASS framebuffer_mode_");hooks->record(mode_names[m]);hooks->record("\n");
    }
#ifdef VITA2HOS_FRAMEBUFFER_GAMMA_PROBE
    /* Owned renderer roundtrip contract only: previous-color passthrough
     * must preserve the seeded RGBA8 bytes with either attachment mode.
     * This is not a Vita hardware oracle. */
    {
        hooks->record("SCOPE owned renderer gamma/fetch roundtrip contract; not a Vita oracle\n");
        const SceGxmColorSurfaceGammaMode gamma_modes[2]={
            SCE_GXM_COLOR_SURFACE_GAMMA_NONE,SCE_GXM_COLOR_SURFACE_GAMMA_BGR};
        const char *gamma_names[2]={"linear","srgb"};
        const unsigned inside[4]={40*64+40,48*64+48,56*64+56,36*64+60};
        const unsigned outside[2]={16*64+8,48*64+16};
        indices16[0]=0;indices16[1]=1;indices16[2]=2;
        sceGxmSetCullMode(context,SCE_GXM_CULL_NONE);
        sceGxmSetFrontPolygonMode(context,SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
        sceGxmSetVertexProgram(context,vertex);
        sceGxmSetFragmentProgram(context,fragments[0]);
        for(unsigned pass=0;pass<2;++pass) {
            SceGxmColorSurface gamma_surface=*surface;
            CHECK(sceGxmColorSurfaceSetGammaMode(&gamma_surface,gamma_modes[pass]));
            for(unsigned i=0;i<64*64;++i)pixels[i]=pattern(i);
            hooks->record("RUN framebuffer_gamma_passthrough_");
            hooks->record(gamma_names[pass]);hooks->record("\n");
            hooks->result("framebuffer_gamma_mode",(int)gamma_modes[pass]);
            CHECK(sceGxmBeginScene(context,0,target,NULL,NULL,NULL,&gamma_surface,NULL));active=1;
            sceGxmSetViewport(context,32,32,32,-32,0.5f,0.5f);
            if(pass==0)
                sceGxmSetRegionClip(context,SCE_GXM_REGION_CLIP_NONE,0,0,63,63);
            else
                sceGxmSetRegionClip(context,SCE_GXM_REGION_CLIP_OUTSIDE,32,0,63,63);
            CHECK(sceGxmSetVertexStream(context,0,positions));
            CHECK(sceGxmSetVertexStream(context,1,coords));
            void *uniform;
            CHECK(sceGxmReserveVertexDefaultUniformBuffer(context,&uniform));
            CHECK(sceGxmSetUniformDataF(uniform,matrix,0,16,identity));
            CHECK(sceGxmReserveFragmentDefaultUniformBuffer(context,&uniform));
            CHECK(sceGxmSetUniformDataF(uniform,clear_color,0,4,secondary_color));
            CHECK(sceGxmDraw(context,SCE_GXM_PRIMITIVE_TRIANGLES,
                SCE_GXM_INDEX_FORMAT_U16,indices16,3));
            CHECK(sceGxmEndScene(context,NULL,NULL));active=0;sceGxmFinish(context);
            int failed=0;
            unsigned max_rgb_delta=0,alpha_mismatches=0,outside_mismatches=0;
            for(unsigned i=0;i<4;++i) {
                unsigned pixel=inside[i];
                uint32_t expected=pattern(pixel),actual=pixels[pixel];
                hooks->result("framebuffer_gamma_inside_pixel",(int)pixel);
                hooks->result("framebuffer_gamma_actual",(int)actual);
                hooks->result("framebuffer_gamma_expected",(int)expected);
                for(unsigned channel=0;channel<4;++channel) {
                    int delta=(int)((actual>>(channel*8))&255)-
                              (int)((expected>>(channel*8))&255);
                    int tolerance=channel==3 ? 0 : 1;
                    unsigned magnitude=(unsigned)(delta<0 ? -delta : delta);
                    if(channel<3 && magnitude>max_rgb_delta)max_rgb_delta=magnitude;
                    if(channel==3 && delta)++alpha_mismatches;
                    if(delta < -tolerance || delta > tolerance)failed=1;
                }
            }
            for(unsigned i=0;i<2;++i) {
                unsigned pixel=outside[i];
                uint32_t expected=pattern(pixel),actual=pixels[pixel];
                hooks->result("framebuffer_gamma_outside_pixel",(int)pixel);
                hooks->result("framebuffer_gamma_actual",(int)actual);
                hooks->result("framebuffer_gamma_expected",(int)expected);
                if(actual!=expected){failed=1;++outside_mismatches;}
            }
            hooks->result("framebuffer_gamma_max_rgb_delta",(int)max_rgb_delta);
            hooks->result("framebuffer_gamma_alpha_mismatches",(int)alpha_mismatches);
            hooks->result("framebuffer_gamma_outside_mismatches",(int)outside_mismatches);
            if(failed) {
                hooks->record("FAIL framebuffer_gamma_passthrough_");
                hooks->record(gamma_names[pass]);hooks->record("\n");goto done;
            }
            hooks->record("PASS framebuffer_gamma_passthrough_");
            hooks->record(gamma_names[pass]);hooks->record("\n");
        }
    }
#endif
    ret=0;
done:
#define CLEANUP(call) do{int error=(call);if(error){hooks->record("FAIL framebuffer_read_cleanup " #call "\n");hooks->result("error",error);ret=-1;}}while(0)
    if(active){CLEANUP(sceGxmEndScene(context,NULL,NULL));sceGxmFinish(context);}
    sceGxmSetCullMode(context,SCE_GXM_CULL_NONE);
    sceGxmSetFrontPolygonMode(context,SCE_GXM_POLYGON_MODE_TRIANGLE_FILL);
    if(vertex)CLEANUP(sceGxmShaderPatcherReleaseVertexProgram(patcher,vertex));
    for(unsigned i=0;i<2;++i)if(fragments[i])CLEANUP(sceGxmShaderPatcherReleaseFragmentProgram(patcher,fragments[i]));
    if(fragment_id)CLEANUP(sceGxmShaderPatcherUnregisterProgram(patcher,fragment_id));
    if(vertex_id)CLEANUP(sceGxmShaderPatcherUnregisterProgram(patcher,vertex_id));
    return ret;
#undef CLEANUP
#undef CHECK
#undef REQUIRE
}
