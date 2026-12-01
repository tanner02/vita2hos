#include <switch.h>
#include <deko3d.h>
#include <uam/compiler_iface.h>
#undef MIN2
#undef MAX2
#undef UNUSED
#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include "config.h"
#include "log.h"
#include "uam_memory_writer.h"
#include "uam_dksh.h"
#include "gxm/bc3_probe.h"
#include "gxm/bc3_probe_oracle.h"
extern "C" {
#include "gxm/shader_code.h"
#include "gxm/texture.h"
#include "gxm/texture_layout.h"
#include "gxm/render_surface.h"
}

#define FLAG VITA2HOS_ROOT_PATH "/shader-math-probe.enabled"
#define REPORT VITA2HOS_ROOT_PATH "/shader-math-probe-v1.txt"
static constexpr unsigned kPasses=4;
static constexpr unsigned kPixels=V2H_BC3_PROBE_WIDTH*V2H_BC3_PROBE_HEIGHT;
static constexpr uint32_t kGuard=64,kOutputOffset=4096,kWorkSize=8192;
static std::atomic<bool> gpu_error;

static bool report(bool fresh,const char *format,...)
{
    FILE *file=std::fopen(REPORT,fresh?"wb":"ab");if(!file)return false;
    va_list args;va_start(args,format);int n=std::vfprintf(file,format,args);va_end(args);
    return std::fclose(file)==0&&n>0;
}
static void debug(void *,const char *context,DkResult result,const char *message)
{
    if(result!=DkResult_Success)gpu_error.store(true);
    LOG("BC3_PROBE_DK context=%s result=%d message=%s",context,(int)result,message);
}
static uint32_t fpscr(){uint32_t value;asm volatile("vmrs %0, fpscr":"=r"(value));return value;}
static void fpscr(uint32_t value){asm volatile("vmsr fpscr, %0"::"r"(value):"memory");}
struct CompileEnvironment {
    uint32_t saved=fpscr();
    CompileEnvironment(){fpscr(saved&~((1U<<24)|(1U<<25)|(3U<<22)));}
    ~CompileEnvironment(){fpscr(saved);}
};

/* No destructor: a timed-out queue retains all allocations until process exit. */
struct Resources {
    DkDevice device{};DkQueue queue{};DkCmdBuf commands{};
    DkMemBlock command_memory{},work{},descriptors{};
    DkMemBlock staging[kPasses]{},images[kPasses]{};
    uint32_t staging_sizes[kPasses]{},image_offsets[kPasses]{},image_sizes[kPasses]{},image_totals[kPasses]{};
    GxmShaderCode *code{};dk_surface_t color{};
    DkShader vertex{},fragment{};bool pending=false;
};

static DkMemBlock memory(DkDevice device,uint32_t size,uint32_t flags)
{
    DkMemBlockMaker maker;dkMemBlockMakerDefaults(&maker,device,size);
    maker.flags=flags;return dkMemBlockCreate(&maker);
}
static bool shader(Resources &r,pipeline_stage stage,const char *source,DkShader &output)
{
    DekoCompiler compiler(stage,3);uint32_t size=0,written=0;
    if(!compiler.CompileGlsl(source)||!v2h_uam_output(compiler,nullptr,0,&size)||
       !size||size>8U*1024U*1024U)return false;
    std::unique_ptr<void,decltype(&std::free)> bytes(std::malloc(size),std::free);
    if(!bytes||!v2h_uam_output(compiler,bytes.get(),size,&written)||written!=size||
       !uam_dksh_valid(bytes.get(),size))return false;
    DkMemBlock code=nullptr;
    if(gxm_shader_code_upload(r.device,&r.code,bytes.get(),size,&code))return false;
    DkShaderMaker maker;dkShaderMakerDefaults(&maker,code,0);dkShaderInitialize(&output,&maker);
    return true;
}
static bool compile_shaders(Resources &r)
{
    static const char *vertex="#version 430\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.0-1.0,0,1);}";
    static const char *fragment=R"GLSL(#version 430
layout(binding=0) uniform sampler2D source_texture;
layout(location=0) out vec4 color;
void main(){vec2 uv=gl_FragCoord.xy/vec2(16.0,8.0);color=texture(source_texture,uv);}
)GLSL";
    uint32_t before=fpscr();bool okay;
    {CompileEnvironment environment;
        okay=shader(r,pipeline_stage_vertex,vertex,r.vertex)&&
             shader(r,pipeline_stage_fragment,fragment,r.fragment);}
    uint32_t after=fpscr();
    if(!report(false,"COMPILE fpscr_before=%08" PRIx32 " fpscr_after=%08" PRIx32 " restored=%u\n",
        before,after,(unsigned)(before==after)))return false;
    return okay&&before==after;
}

static bool make_texture_layout(unsigned pass,const uint8_t *blocks,GxmTextureLayout *layout)
{
    SceGxmTexture texture{};
    int ret;
    if(pass&1U)
        ret=sceGxmTextureInitSwizzled(&texture,blocks,SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR,
            V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT,1);
    else
        ret=sceGxmTextureInitLinear(&texture,blocks,SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR,
            V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT,1);
    if(ret)return false;
    if(pass>=2&&sceGxmTextureSetGammaMode(&texture,SCE_GXM_TEXTURE_GAMMA_BGR))return false;
    return gxm_texture_get_linear_layout((const SceGxmTextureInner *)&texture,layout)==0;
}

static uint32_t align_up(uint32_t value,uint32_t alignment)
{
    if(!alignment||(alignment&(alignment-1U))||value>UINT32_MAX-(alignment-1U))return 0;
    return (value+alignment-1U)&~(alignment-1U);
}
static bool prepare_image(Resources &r,unsigned pass,const GxmTextureLayout &layout,
    const uint8_t *source)
{
    DkImageLayoutMaker maker;DkImageLayout native_layout;
    dkImageLayoutMakerDefaults(&maker,r.device);
    maker.format=layout.format;maker.dimensions[0]=layout.width;maker.dimensions[1]=layout.height;
    if(gxm_texture_native_one_gob(&layout)) {
        maker.flags|=DkImageFlags_CustomTileSize;maker.tileSize=DkTileSize_OneGob;
    }
    dkImageLayoutInitialize(&native_layout,&maker);
    uint64_t image_size=dkImageLayoutGetSize(&native_layout);
    uint32_t alignment=dkImageLayoutGetAlignment(&native_layout);
    if(!image_size||image_size>UINT32_MAX||!alignment||(alignment&(alignment-1U)))return false;
    if(alignment<DK_MEMBLOCK_ALIGNMENT)alignment=DK_MEMBLOCK_ALIGNMENT;
    uint32_t offset=align_up(alignment,alignment);
    if(!offset||offset>UINT32_MAX-alignment||image_size>UINT32_MAX-offset-alignment)return false;
    uint32_t total=align_up(offset+(uint32_t)image_size+alignment,alignment);
    if(!offset||!total)return false;
    r.image_offsets[pass]=offset;r.image_sizes[pass]=(uint32_t)image_size;r.image_totals[pass]=total;
    r.images[pass]=memory(r.device,total,
        DkMemBlockFlags_CpuUncached|DkMemBlockFlags_GpuCached|DkMemBlockFlags_Image);
    if(!r.images[pass])return false;
    auto *image_bytes=static_cast<uint8_t *>(dkMemBlockGetCpuAddr(r.images[pass]));
    if(!image_bytes)return false;
    std::memset(image_bytes,0xa5,total);
    DkImage image;dkImageInitialize(&image,&native_layout,r.images[pass],offset);
    DkImageView view;dkImageViewDefaults(&view,&image);
    std::memcpy(view.swizzle,layout.swizzle,sizeof(view.swizzle));
    DkImageDescriptor image_descriptor;dkImageDescriptorInitialize(&image_descriptor,&view,false,false);
    DkSampler sampler;dkSamplerDefaults(&sampler);sampler.minFilter=DkFilter_Nearest;
    sampler.magFilter=DkFilter_Nearest;sampler.mipFilter=DkMipFilter_None;
    sampler.wrapMode[0]=sampler.wrapMode[1]=DkWrapMode_ClampToEdge;
    DkSamplerDescriptor sampler_descriptor;dkSamplerDescriptorInitialize(&sampler_descriptor,&sampler);
    auto *descriptor_bytes=static_cast<uint8_t *>(dkMemBlockGetCpuAddr(r.descriptors));
    if(!descriptor_bytes)return false;
    std::memset(descriptor_bytes,0,1024);
    std::memcpy(descriptor_bytes,&image_descriptor,sizeof(image_descriptor));
    std::memcpy(descriptor_bytes+sizeof(image_descriptor),&sampler_descriptor,sizeof(sampler_descriptor));

    uint32_t stage_size=align_up(layout.size+2U*kGuard,DK_MEMBLOCK_ALIGNMENT);
    if(!stage_size)return false;
    r.staging_sizes[pass]=stage_size;
    r.staging[pass]=memory(r.device,stage_size,
        DkMemBlockFlags_CpuCached|DkMemBlockFlags_GpuCached|DkMemBlockFlags_Image);
    if(!r.staging[pass])return false;
    auto *stage_bytes=static_cast<uint8_t *>(dkMemBlockGetCpuAddr(r.staging[pass]));
    if(!stage_bytes)return false;
    std::memset(stage_bytes,0xa5,stage_size);
    int packed=gxm_texture_pack_linear(&layout,source,layout.source_size,
        stage_bytes+kGuard,layout.size);
    if(packed||dkMemBlockFlushCpuCache(r.staging[pass],0,stage_size)!=DkResult_Success)return false;

    dkCmdBufClear(r.commands);dkCmdBufAddMemory(r.commands,r.command_memory,0,65536);
    DkImageRect image_rect={0,0,0,V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT,1};
    DkCopyBuf input_buffer={dkMemBlockGetGpuAddr(r.staging[pass])+kGuard,layout.pitch,layout.size};
    dkCmdBufBarrier(r.commands,DkBarrier_Full,DkInvalidateFlags_L2Cache);
    dkCmdBufCopyBufferToImage(r.commands,&input_buffer,&view,&image_rect,0);
    dkCmdBufBarrier(r.commands,DkBarrier_Full,DkInvalidateFlags_Image|DkInvalidateFlags_L2Cache);
    DkImageView output_view=r.color.view;const DkImageView *target=&output_view;
    dkCmdBufBindRenderTargets(r.commands,&target,1,nullptr);
    DkRasterizerState raster;dkRasterizerStateDefaults(&raster);raster.cullMode=DkFace_None;
    DkDepthStencilState depth;dkDepthStencilStateDefaults(&depth);
    depth.depthTestEnable=false;depth.depthWriteEnable=false;depth.stencilTestEnable=false;
    DkColorState color;dkColorStateDefaults(&color);dkColorStateSetBlendEnable(&color,0,false);
    DkColorWriteState write;dkColorWriteStateDefaults(&write);dkColorWriteStateSetMask(&write,0,DkColorMask_RGBA);
    DkMultisampleState multisample;dkMultisampleStateDefaults(&multisample);
    dkCmdBufBindRasterizerState(r.commands,&raster);dkCmdBufBindDepthStencilState(r.commands,&depth);
    dkCmdBufBindColorState(r.commands,&color);dkCmdBufBindColorWriteState(r.commands,&write);
    dkCmdBufBindMultisampleState(r.commands,&multisample);
    DkViewport viewport={0,0,(float)V2H_BC3_PROBE_WIDTH,(float)V2H_BC3_PROBE_HEIGHT,0,1};
    DkScissor scissor={0,0,V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT};
    dkCmdBufSetViewports(r.commands,0,&viewport,1);dkCmdBufSetScissors(r.commands,0,&scissor,1);
    dkCmdBufClearColorFloat(r.commands,0,DkColorMask_RGBA,0,0,0,0);
    DkGpuAddr descriptor_address=dkMemBlockGetGpuAddr(r.descriptors);
    dkCmdBufBindImageDescriptorSet(r.commands,descriptor_address,1);
    dkCmdBufBindSamplerDescriptorSet(r.commands,descriptor_address+sizeof(image_descriptor),1);
    dkCmdBufBindTexture(r.commands,DkStage_Fragment,0,dkMakeTextureHandle(0,0));
    const DkShader *shaders[]={&r.vertex,&r.fragment};
    dkCmdBufBindShaders(r.commands,DkStageFlag_Vertex|DkStageFlag_Fragment,shaders,2);
    auto *work_bytes=static_cast<uint8_t *>(dkMemBlockGetCpuAddr(r.work));
    if(!work_bytes)return false;
    std::memset(work_bytes,0xa5,kWorkSize);
    dkCmdBufDraw(r.commands,DkPrimitive_Triangles,3,1,0,0);
    dkCmdBufBarrier(r.commands,DkBarrier_Full,DkInvalidateFlags_Image);
    DkImageRect read_rect={0,0,0,V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT,1};
    DkCopyBuf result={dkMemBlockGetGpuAddr(r.work)+kOutputOffset,V2H_BC3_PROBE_WIDTH*4,kPixels*4};
    dkCmdBufCopyImageToBuffer(r.commands,&r.color.view,&read_rect,&result,0);
    dkCmdBufBarrier(r.commands,DkBarrier_Full,0);
    if(gpu_error.load())return false;
    dkQueueSubmitCommands(r.queue,dkCmdBufFinishList(r.commands));r.pending=true;
    DkFence fence{};dkQueueSignalFence(r.queue,&fence,true);dkQueueFlush(r.queue);
    DkResult waited=dkFenceWait(&fence,5000000000LL);
    if(waited!=DkResult_Success) {
        LOG("BC3_PROBE_FENCE pass=%u result=%d queue_error=%u",pass,(int)waited,
            (unsigned)dkQueueIsInErrorState(r.queue));
        (void)report(false,"FAIL phase=fence pass=%u result=%d resources=retained\n",pass,(int)waited);
        return false;
    }
    r.pending=false;
    if(gpu_error.load())return false;
    if(!report(false,"UPLOAD pass=%u layout=%s format=%s bytes=%u pitch=%u size=%u tile_one_gob=%u\n",
        pass,(pass&1U)?"swizzled":"linear",pass>=2?"bc3-srgb":"bc3-unorm",
        layout.source_size,layout.pitch,layout.size,(unsigned)gxm_texture_native_one_gob(&layout)))return false;
    return true;
}

static bool compare_pixels(Resources &r,unsigned pass,const uint8_t *row_major_blocks)
{
    auto *work=static_cast<const uint8_t *>(dkMemBlockGetCpuAddr(r.work));
    if(!work)return false;
    char path[256];int n=std::snprintf(path,sizeof(path),VITA2HOS_ROOT_PATH "/bc3-probe-result-%u.rgba",pass);
    if(n<=0||(size_t)n>=sizeof(path))return false;
    FILE *result_file=std::fopen(path,"wb");if(!result_file)return false;
    bool result_ok=std::fwrite(work+kOutputOffset,1,kPixels*4,result_file)==kPixels*4;
    if(std::fclose(result_file))result_ok=false;
    if(!result_ok) {
        (void)report(false,"FAIL phase=result_file pass=%u path=%s\n",pass,path);return false;
    }
    if(!report(false,"READBACK pass=%u path=%s bytes=%u\n",pass,path,kPixels*4))return false;
    for(unsigned i=0;i<kOutputOffset;i++)if(work[i]!=0xa5) {
        (void)report(false,"MISMATCH phase=result_guard pass=%u offset=%u actual=%02x\n",pass,i,work[i]);return false;
    }
    for(unsigned i=kOutputOffset+kPixels*4;i<kWorkSize;i++)if(work[i]!=0xa5) {
        (void)report(false,"MISMATCH phase=result_guard pass=%u offset=%u actual=%02x\n",pass,i,work[i]);return false;
    }
    const auto *stage=static_cast<const uint8_t *>(dkMemBlockGetCpuAddr(r.staging[pass]));
    for(unsigned i=0;i<r.staging_sizes[pass];i++)if((i<kGuard||i>=kGuard+128U)&&stage[i]!=0xa5) {
        (void)report(false,"MISMATCH phase=source_guard pass=%u offset=%u actual=%02x\n",pass,i,stage[i]);return false;
    }
    const auto *image=static_cast<const uint8_t *>(dkMemBlockGetCpuAddr(r.images[pass]));
    for(unsigned i=0;i<r.image_offsets[pass];i++)if(image[i]!=0xa5) {
        (void)report(false,"MISMATCH phase=image_guard pass=%u side=prefix offset=%u\n",pass,i);return false;
    }
    for(unsigned i=r.image_offsets[pass]+r.image_sizes[pass];i<r.image_totals[pass];i++)if(image[i]!=0xa5) {
        (void)report(false,"MISMATCH phase=image_guard pass=%u side=suffix offset=%u\n",pass,i);return false;
    }
    std::array<double,V2H_BC3_PROBE_WIDTH*V2H_BC3_PROBE_HEIGHT*4> ideal{};
    std::array<double,V2H_BC3_PROBE_WIDTH*V2H_BC3_PROBE_HEIGHT*4> endpoint_range{};
    std::array<uint8_t,V2H_BC3_PROBE_WIDTH*V2H_BC3_PROBE_HEIGHT*4> endpoint0{},endpoint1{},exact{};
    std::array<uint8_t,V2H_BC3_PROBE_WIDTH*V2H_BC3_PROBE_HEIGHT*4> ideal_bytes{};
    for(unsigned by=0;by<2;by++)for(unsigned bx=0;bx<4;bx++) {
        const uint8_t *block=row_major_blocks+(by*4U+bx)*16U;
        double decoded[64],ranges[64];uint8_t e0[64],e1[64],is_exact[64],decoded_bytes[64];
        v2h_bc3_probe_reference_block(block,decoded,e0,e1,ranges,is_exact);
        v2h_bc3_probe_decode_block(block,decoded_bytes);
        for(unsigned py=0;py<4;py++)for(unsigned px=0;px<4;px++) {
            unsigned x=bx*4U+px,y=by*4U+py;
            unsigned dst=(y*V2H_BC3_PROBE_WIDTH+x)*4U,src=(py*4U+px)*4U;
            std::memcpy(ideal.data()+dst,decoded+src,sizeof(double)*4);
            std::memcpy(endpoint_range.data()+dst,ranges+src,sizeof(double)*4);
            std::memcpy(endpoint0.data()+dst,e0+src,4);
            std::memcpy(endpoint1.data()+dst,e1+src,4);
            std::memcpy(exact.data()+dst,is_exact+src,4);
            std::memcpy(ideal_bytes.data()+dst,decoded_bytes+src,4);
        }
    }
    unsigned violations=0,max_delta=0,first_x=0,first_y=0;
    uint8_t first_expected[4]{},first_actual[4]{};bool have_first=false;
    for(unsigned y=0;y<V2H_BC3_PROBE_HEIGHT;y++)for(unsigned x=0;x<V2H_BC3_PROBE_WIDTH;x++) {
        unsigned pixel_index=(y*V2H_BC3_PROBE_WIDTH+x)*4U;
        const uint8_t *actual=work+kOutputOffset+(y*V2H_BC3_PROBE_WIDTH+x)*4;
        bool bad=false;
        for(unsigned c=0;c<4;c++) {
            unsigned at=pixel_index+c;
            bool srgb=pass>=2&&c<3;
            uint8_t want=ideal_bytes[at];
            if(srgb)want=v2h_bc3_probe_quantize(v2h_bc3_probe_srgb_byte(want));
            unsigned delta=(unsigned)std::abs((int)actual[c]-(int)want);
            if(delta>max_delta)max_delta=delta;
            bool require_exact=exact[at]&&(c==3||!srgb);
            if(!v2h_bc3_probe_component_matches_range(actual[c],ideal[at],endpoint_range[at],
                require_exact,srgb))bad=true;
        }
        if(bad) {
            if(!have_first) {
                have_first=true;first_x=x;first_y=y;
                for(unsigned c=0;c<4;c++) {
                    unsigned at=pixel_index+c;bool srgb=pass>=2&&c<3;
                    first_expected[c]=ideal_bytes[at];
                    if(srgb)first_expected[c]=v2h_bc3_probe_quantize(v2h_bc3_probe_srgb_byte(first_expected[c]));
                }
                std::memcpy(first_actual,actual,4);
            }
            ++violations;
        }
    }
    if(violations) {
        (void)report(false,"BOUNDS_VIOLATION phase=pixels pass=%u count=%u first_x=%u first_y=%u ideal_rgba8=%u,%u,%u,%u actual=%u,%u,%u,%u ideal_max_delta=%u\n",
            pass,violations,first_x,first_y,first_expected[0],first_expected[1],first_expected[2],first_expected[3],
            first_actual[0],first_actual[1],first_actual[2],first_actual[3],max_delta);
        return false;
    }
    return report(false,"RESULT pass=%u pixels=%u ideal_max_delta=%u bound_violations=0 model=d3d11_3_bc1_5_endpoint_range srgb_pretransfer_ulp=1 rgba8_round=half_unit alpha_endpoints_extremes_exact=1 guards=1\n",
        pass,kPixels,max_delta);
}

static void cleanup(Resources &r)
{
    if(r.commands)dkCmdBufDestroy(r.commands);
    if(r.queue)dkQueueDestroy(r.queue);
    dk_surface_destroy(&r.color);gxm_shader_code_clear(&r.code);
    if(r.work)dkMemBlockDestroy(r.work);
    if(r.descriptors)dkMemBlockDestroy(r.descriptors);
    if(r.command_memory)dkMemBlockDestroy(r.command_memory);
    for(unsigned i=0;i<kPasses;i++) {
        if(r.images[i])dkMemBlockDestroy(r.images[i]);
        if(r.staging[i])dkMemBlockDestroy(r.staging[i]);
    }
    if(r.device)dkDeviceDestroy(r.device);
}

static int run(Resources &r)
{
    alignas(16) static uint8_t blocks[V2H_BC3_PROBE_BLOCKS*16U];
    alignas(16) uint8_t swizzled[V2H_BC3_PROBE_BLOCKS*16U];
    v2h_bc3_probe_make_blocks(blocks);
    v2h_bc3_probe_make_swizzled(blocks,swizzled);
    gpu_error.store(false);
    DkDeviceMaker device;dkDeviceMakerDefaults(&device);device.flags=DkDeviceFlags_YAxisPointsDown;device.cbDebug=debug;
    r.device=dkDeviceCreate(&device);if(!r.device)return -1;
    DkQueueMaker queue;dkQueueMakerDefaults(&queue,r.device);queue.flags=DkQueueFlags_Graphics;
    r.queue=dkQueueCreate(&queue);if(!r.queue)return -1;
    r.command_memory=memory(r.device,65536,DkMemBlockFlags_CpuUncached|DkMemBlockFlags_GpuCached);
    r.work=memory(r.device,kWorkSize,DkMemBlockFlags_CpuUncached|DkMemBlockFlags_GpuCached);
    r.descriptors=memory(r.device,DK_MEMBLOCK_ALIGNMENT,DkMemBlockFlags_CpuUncached|DkMemBlockFlags_GpuCached);
    if(!r.command_memory||!r.work||!r.descriptors)return -1;
    auto *work_bytes=static_cast<uint8_t *>(dkMemBlockGetCpuAddr(r.work));
    if(!work_bytes)return -1;
    std::memset(work_bytes,0xa5,kWorkSize);
    DkCmdBufMaker commands;dkCmdBufMakerDefaults(&commands,r.device);r.commands=dkCmdBufCreate(&commands);
    if(!r.commands||!compile_shaders(r)||
       !dk_surface_create(r.device,&r.color,V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT,
           DkImageFormat_RGBA8_Unorm,DkImageFlags_UsageRender|DkImageFlags_Usage2DEngine))return -1;
    if(!report(false,"BEGIN dimensions=%ux%u blocks=%u passes=linear-unorm,swizzled-unorm,linear-srgb,swizzled-srgb owned=1\n",
        V2H_BC3_PROBE_WIDTH,V2H_BC3_PROBE_HEIGHT,V2H_BC3_PROBE_BLOCKS))return -1;
    for(unsigned pass=0;pass<kPasses;pass++) {
        const uint8_t *source=(pass&1U)?swizzled:blocks;GxmTextureLayout layout{};
        if(!make_texture_layout(pass,source,&layout)||layout.width!=V2H_BC3_PROBE_WIDTH||
           layout.height!=V2H_BC3_PROBE_HEIGHT||layout.block_bytes!=16||
           layout.source_size!=V2H_BC3_PROBE_BLOCKS*16U) {
            (void)report(false,"FAIL phase=layout pass=%u\n",pass);return -1;
        }
        if(!prepare_image(r,pass,layout,source)) {
            if(r.pending)return -2;
            (void)report(false,"FAIL phase=upload_draw_readback pass=%u\n",pass);return -1;
        }
        if(!compare_pixels(r,pass,blocks))return -1;
    }
    return 1;
}

int gxm_bc3_probe(void)
{
    if(!report(true,"NATIVE_BC3_PROBE owned_blocks=8 dimensions=16x8\n"))return -1;
    Resources resources;int result=run(resources);
    if(result==-2||resources.pending)return -2;
    cleanup(resources);
    if(result<0){(void)report(false,"FAIL complete=0\n");return -1;}
    return report(false,"PASS bounded_consistency=1 bit_exact_proven=0 full_bc_conformance=0 passes=4 pixels_per_pass=128 guards=1\n")?1:-1;
}
