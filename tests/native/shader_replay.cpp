/* Optional fixed-layout native replay fixture. See tests/native/README.md. */
#include <switch.h>
#include <deko3d.h>
#include <uam/compiler_iface.h>
/* Mesa and the runtime logger use the same local macro names. */
#undef MIN2
#undef MAX2
#undef UNUSED
#include <cinttypes>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <atomic>
#include <array>
#include <vector>
#include <algorithm>
#include "config.h"
#include "log.h"
#include "uam_memory_writer.h"
#include "uam_dksh.h"
#include "gxm/shader_math_probe.h"
extern "C" {
#include "gxm/texture_staging.h"
#include "gxm/gxm_to_dk.h"
#include "gxm/shader_code.h"
#include "gxm/render_surface.h"
}

#define FLAG VITA2HOS_ROOT_PATH "/shader-math-probe.enabled"
#define REPORT VITA2HOS_ROOT_PATH "/shader-math-probe-v1.txt"
static std::atomic<bool> gpu_error;
static unsigned math_optimization=3;
static void debug(void *,const char *context,DkResult result,const char *message)
{
    if(result!=DkResult_Success)gpu_error.store(true);
    LOG("SHADER_MATH_DK context=%s result=%d message=%s",context,(int)result,message);
}
static bool report(bool fresh,const char *format,...)
{
    FILE *file=std::fopen(REPORT,fresh?"wb":"ab");if(!file)return false;
    va_list args;va_start(args,format);int n=std::vfprintf(file,format,args);va_end(args);
    return std::fclose(file)==0 && n>0;
}
static uint32_t fpscr(){uint32_t value;asm volatile("vmrs %0, fpscr":"=r"(value));return value;}
static void fpscr(uint32_t value){asm volatile("vmsr fpscr, %0"::"r"(value):"memory");}
struct CompileEnvironment {
    uint32_t saved=fpscr();
    CompileEnvironment(){fpscr(saved & ~((1U<<24)|(1U<<25)|(3U<<22)));}
    ~CompileEnvironment(){fpscr(saved);}
};
/* No destructor: a timed-out GPU retains every allocation until process exit. */
struct Resources {
    DkDevice device{};DkQueue queue{};DkCmdBuf commands{};
    DkMemBlock command_memory{},data{};GxmShaderCode *code{};
    dk_surface_t textures[2]{};dk_surface_t color{};DkShader vertex{},fragment{},constant{};bool pending=false;
    GxmTextureStaging *texture_staging=nullptr;
};
static DkMemBlock memory(DkDevice device,uint32_t size)
{
    DkMemBlockMaker maker;dkMemBlockMakerDefaults(&maker,device,size);
    maker.flags=DkMemBlockFlags_CpuUncached|DkMemBlockFlags_GpuCached;
    return dkMemBlockCreate(&maker);
}
static bool shader(Resources &r,pipeline_stage stage,const char *source,DkShader &output,unsigned optimization=3)
{
    DekoCompiler compiler(stage,optimization);uint32_t size=0,written=0;
    if(!compiler.CompileGlsl(source) || !v2h_uam_output(compiler,nullptr,0,&size) || size>8U*1024U*1024U)return false;
    std::unique_ptr<void,decltype(&std::free)> bytes(std::malloc(size),std::free);
    if(!bytes || !v2h_uam_output(compiler,bytes.get(),size,&written) || written!=size || !uam_dksh_valid(bytes.get(),size))return false;
    DkMemBlock code=nullptr;
    if(gxm_shader_code_upload(r.device,&r.code,bytes.get(),size,&code))return false;
    DkShaderMaker maker;dkShaderMakerDefaults(&maker,code,0);dkShaderInitialize(&output,&maker);
    return true;
}
/* Fixed-layout hardware experiment. File sizes fixed to strictly decoded capture.
 * No game source/assets are linked into or distributed with the executable. */
static std::vector<char> input(const char *name,size_t exact=0)
{
    char path[256];std::snprintf(path,sizeof(path),VITA2HOS_ROOT_PATH "/native-replay/%s",name);
    FILE *f=std::fopen(path,"rb");if(!f)return {};
    if(std::fseek(f,0,SEEK_END)){std::fclose(f);return {};}
    long n=std::ftell(f);if(n<=0 || n>3*1024*1024 || (exact && (size_t)n!=exact)){std::fclose(f);return {};}
    std::rewind(f);std::vector<char> bytes((size_t)n+1,0);
    bool ok=std::fread(bytes.data(),1,n,f)==(size_t)n;if(std::fclose(f))ok=false;
    if(!ok)return {};
    bytes.resize(n);return bytes;
}
struct ReplayTexture { unsigned slot=0; SceGxmTextureInner descriptor{}; GxmTextureMipChain chain{}; std::vector<char> source; DkMemBlock levels[GXM_TEXTURE_MAX_MIP_LEVELS]{}; DkMemBlock image_block{}; };
struct ReplayConfig { unsigned width=0,height=0,pitch=0,gamma=0,count=0; ReplayTexture textures[2]; };
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
/* Return 0 when absent, 1 when present and valid, -1 for any malformed config/input. */
static int replay_config(ReplayConfig &c,std::vector<char> &initial)
{
    char path[256];std::snprintf(path,sizeof(path),VITA2HOS_ROOT_PATH "/native-replay/replay-config.bin");
    FILE *f=std::fopen(path,"rb");if(!f)return errno==ENOENT?0:-1;
    unsigned char raw[81];size_t n=std::fread(raw,1,sizeof(raw),f);bool err=std::ferror(f)!=0;int close=std::fclose(f);
    if(err||close||n!=80||std::memcmp(raw,"V2HRP001",8))return -1;
    c.width=le32(raw+8);c.height=le32(raw+12);c.pitch=le32(raw+16);c.gamma=le32(raw+20);c.count=le32(raw+24);
    if(le32(raw+28)!=0||c.width!=960||c.height!=544||c.pitch!=c.width*4||c.gamma>1||c.count!=2)return -1;
    unsigned seen=0;
    for(unsigned i=0;i<2;++i){const unsigned char *p=raw+32+i*24;auto &t=c.textures[i];t.slot=le32(p);uint32_t words[4];for(unsigned j=0;j<4;++j)words[j]=le32(p+4+j*4);uint32_t size=le32(p+20);
        if(t.slot>=16||(seen&(1U<<t.slot))||!size||size>128*1024)return -1;
        seen|=1U<<t.slot;
        std::memcpy(&t.descriptor,words,sizeof(words));t.descriptor.data_addr=0;
        if(gxm_base_format_is_paletted_format(gxm_texture_get_base_format(gxm_texture_get_format(&t.descriptor))))return -1;
        t.descriptor.palette_addr=0;
        if(t.descriptor.uaddr_mode>=SCE_GXM_TEXTURE_ADDR_CLAMP_IGNORE_BORDER||t.descriptor.vaddr_mode>=SCE_GXM_TEXTURE_ADDR_CLAMP_IGNORE_BORDER||t.descriptor.uaddr_mode==SCE_GXM_TEXTURE_ADDR_REPEAT_IGNORE_BORDER||t.descriptor.vaddr_mode==SCE_GXM_TEXTURE_ADDR_REPEAT_IGNORE_BORDER||t.descriptor.mag_filter>SCE_GXM_TEXTURE_FILTER_LINEAR)return -1;
        uint32_t type=gxm_texture_get_type(&t.descriptor);if(type!=SCE_GXM_TEXTURE_LINEAR&&type!=SCE_GXM_TEXTURE_LINEAR_STRIDED&&type!=SCE_GXM_TEXTURE_SWIZZLED&&type!=SCE_GXM_TEXTURE_SWIZZLED_ARBITRARY&&type!=SCE_GXM_TEXTURE_TILED)return -1;
        if(type!=SCE_GXM_TEXTURE_LINEAR_STRIDED&&t.descriptor.min_filter>SCE_GXM_TEXTURE_FILTER_LINEAR)return -1;
        if(gxm_texture_get_width(&t.descriptor)>4096||gxm_texture_get_height(&t.descriptor)>4096||gxm_texture_get_mip_chain(&t.descriptor,&t.chain)||!t.chain.count||t.chain.count>GXM_TEXTURE_MAX_MIP_LEVELS||t.chain.source_size!=size||t.chain.levels[0].yuv_format)return -1;
        t.source=input(i?"texture-1.bin":"texture-0.bin",size);if(t.source.empty())return -1;
        for(unsigned l=0;l<t.chain.count;++l)if(t.chain.levels[l].yuv_format||!t.chain.levels[l].source_size||t.chain.offsets[l]>size||t.chain.levels[l].source_size>size-t.chain.offsets[l])return -1;
    }
    initial=input("initial-color.bin",(size_t)c.pitch*c.height);return initial.empty()?-1:1;
}
static int run(Resources &r)
{
    constexpr unsigned width=960,height=544,pixels=width*height,out_offset=4*1024*1024,initial_offset=8*1024*1024;
    ReplayConfig config{};std::vector<char> initial;int configured=replay_config(config,initial);if(configured<0)return -1;
    if(!report(false,"REPLAY_MODE mode=%s config=%s width=%u height=%u pitch=%u gamma=%u textures=%u slots=%u,%u\n",configured?"captured":"legacy","replay-config.bin",width,height,configured?config.pitch:0,configured?config.gamma:0,configured?config.count:2,configured?config.textures[0].slot:0,configured?config.textures[1].slot:15))return -1;
    if(configured)for(unsigned i=0;i<2;++i){const auto &t=config.textures[i];if(!report(false,"TEXTURE slot=%u width=%u height=%u mips=%u format=0x%08x dk_format=%u source_size=%u uaddr=%u vaddr=%u min=%u mag=%u mip=%u lod_min=%u lod_bias=%u\n",t.slot,t.chain.levels[0].width,t.chain.levels[0].height,t.chain.count,(unsigned)gxm_texture_get_format(&t.descriptor),(unsigned)t.chain.levels[0].format,t.chain.source_size,(unsigned)t.descriptor.uaddr_mode,(unsigned)t.descriptor.vaddr_mode,(unsigned)t.descriptor.min_filter,(unsigned)t.descriptor.mag_filter,(unsigned)t.descriptor.mip_filter,(unsigned)(t.descriptor.lod_min0|(t.descriptor.lod_min1<<2)),(unsigned)t.descriptor.lod_bias))return -1;}
    auto vertex=input("vertex.glsl"),fragment=input("fragment.glsl"),reference=input("expected.bin",pixels*4);
    if(vertex.empty() || fragment.empty() || reference.empty())return -1;
    vertex.push_back(0);fragment.push_back(0);
    struct Part {const char *name;unsigned size,offset;};
    const std::array<Part,5> parts{{{"vertex.bin",224,0},{"indices.bin",12,512},{"vertex-uniform.bin",208,768},{"vertex-common.bin",36,1024},{"fragment-common.bin",0,1280}}};
    std::array<std::vector<char>,5> part_data;for(unsigned i=0;i<parts.size();++i){part_data[i]=input(parts[i].name,parts[i].size);if(part_data[i].empty())return -1;}
    if(part_data[4].size()!=20 && part_data[4].size()!=24)return -1;
    if(!report(false,"REPLAY_FRAGMENT_COMMON bytes=%zu gamma_field_offset=20\n",part_data[4].size()))return -1;
    for(unsigned i=0;i<6;++i){uint16_t index;std::memcpy(&index,part_data[1].data()+i*2,2);if(index>=4)return -1;}
    gpu_error.store(false);DkDeviceMaker maker;dkDeviceMakerDefaults(&maker);
    maker.flags=DkDeviceFlags_YAxisPointsDown;maker.cbDebug=debug;r.device=dkDeviceCreate(&maker);if(!r.device)return -1;
    DkQueueMaker qm;dkQueueMakerDefaults(&qm,r.device);qm.flags=DkQueueFlags_Graphics;r.queue=dkQueueCreate(&qm);if(!r.queue)return -1;
    r.command_memory=memory(r.device,65536);r.data=memory(r.device,16*1024*1024);if(!r.command_memory || !r.data)return -1;
    auto *bytes=static_cast<unsigned char*>(dkMemBlockGetCpuAddr(r.data));if(!bytes)return -1;std::memset(bytes,0,16*1024*1024);
    const DkGpuAddr gpu=dkMemBlockGetGpuAddr(r.data);
    for(unsigned i=0;i<parts.size();++i)std::memcpy(bytes+parts[i].offset,part_data[i].data(),part_data[i].size());
    DkCmdBufMaker cm;dkCmdBufMakerDefaults(&cm,r.device);r.commands=dkCmdBufCreate(&cm);if(!r.commands)return -1;
    if(configured)std::memcpy(bytes+initial_offset,initial.data(),initial.size());
    for(unsigned i=0;i<2;++i){
      if(configured){
        auto &t=config.textures[i];DkImageLayoutMaker lm;DkImageLayout layout;dkImageLayoutMakerDefaults(&lm,r.device);
        lm.format=t.chain.levels[0].format;lm.type=DkImageType_2D;lm.dimensions[0]=t.chain.levels[0].width;lm.dimensions[1]=t.chain.levels[0].height;lm.mipLevels=t.chain.count;
        if(gxm_texture_native_one_gob(&t.chain.levels[0])){lm.flags|=DkImageFlags_CustomTileSize;lm.tileSize=DkTileSize_OneGob;}
        dkImageLayoutInitialize(&layout,&lm);
        for(unsigned l=0;l<t.chain.count;++l)if(gxm_texture_stage(r.device,&r.texture_staging,&t.chain.levels[l],t.source.data()+t.chain.offsets[l],t.source.size()-t.chain.offsets[l],&t.levels[l]))return -1;
        if(gxm_texture_allocate_image(r.device,&r.texture_staging,dkImageLayoutGetSize(&layout),&t.image_block))return -1;
        dkImageInitialize(&r.textures[i].image,&layout,t.image_block,0);dkImageViewDefaults(&r.textures[i].view,&r.textures[i].image);
        r.textures[i].view.swizzle[0]=t.chain.levels[0].swizzle[0];r.textures[i].view.swizzle[1]=t.chain.levels[0].swizzle[1];r.textures[i].view.swizzle[2]=t.chain.levels[0].swizzle[2];r.textures[i].view.swizzle[3]=t.chain.levels[0].swizzle[3];
        continue;
      }
        const unsigned w=i?2:1024,h=i?2:2048,stride=i?32:1024,offset=i?3*1024*1024:65536;
        auto v=input(i?"clip.bin":"atlas.bin",w*h);if(v.empty())return -1;
        for(unsigned y=0;y<h;++y)std::memcpy(bytes+offset+y*stride,v.data()+y*w,w);
        DkImageLayoutMaker lm;dkImageLayoutMakerDefaults(&lm,r.device);lm.flags=DkImageFlags_PitchLinear;
        lm.format=DkImageFormat_R8_Unorm;lm.type=DkImageType_2D;lm.dimensions[0]=w;lm.dimensions[1]=h;lm.pitchStride=stride;
        DkImageLayout layout;dkImageLayoutInitialize(&layout,&lm);
        if(dkImageLayoutGetSize(&layout)>stride*h || offset%dkImageLayoutGetAlignment(&layout))return -1;
        dkImageInitialize(&r.textures[i].image,&layout,r.data,offset);dkImageViewDefaults(&r.textures[i].view,&r.textures[i].image);
        for(unsigned j=0;j<3;++j)r.textures[i].view.swizzle[j]=DkImageSwizzle_Red;
        r.textures[i].view.swizzle[3]=DkImageSwizzle_One;
    }
    if(!dk_surface_create(r.device,&r.color,width,height,DkImageFormat_RGBA8_Unorm,DkImageFlags_UsageRender|DkImageFlags_Usage2DEngine|DkImageFlags_UsageLoadStore))return -1;
    struct Descriptors {DkImageDescriptor images[33];DkSamplerDescriptor samplers[32];} desc{};
    static_assert(sizeof(desc)<16384);
    for(unsigned i=0;i<2;++i){unsigned slot=configured?config.textures[i].slot:(i?15:0);
        dkImageDescriptorInitialize(&desc.images[slot],&r.textures[i].view,false,false);
        DkSampler sampler;dkSamplerDefaults(&sampler);
        if(configured){auto &d=config.textures[i].descriptor;auto &chain=config.textures[i].chain;
            sampler.wrapMode[0]=gxm_texture_addr_mode_to_dk_wrap_mode((SceGxmTextureAddrMode)d.uaddr_mode);sampler.wrapMode[1]=gxm_texture_addr_mode_to_dk_wrap_mode((SceGxmTextureAddrMode)d.vaddr_mode);
            const bool strided=gxm_texture_get_type(&d)==SCE_GXM_TEXTURE_LINEAR_STRIDED;sampler.minFilter=gxm_texture_filter_to_dk_filter((SceGxmTextureFilter)(strided?d.mag_filter:d.min_filter));sampler.magFilter=gxm_texture_filter_to_dk_filter((SceGxmTextureFilter)d.mag_filter);sampler.mipFilter=chain.count==1?DkMipFilter_None:(d.mip_filter?DkMipFilter_Linear:DkMipFilter_Nearest);sampler.lodClampMax=chain.count-1;if(!strided){unsigned minimum=d.lod_min0|(d.lod_min1<<2);sampler.lodClampMin=minimum<chain.count?minimum:chain.count-1;sampler.lodBias=((float)d.lod_bias-31.0f)/8.0f;}
        }else{sampler.minFilter=sampler.magFilter=DkFilter_Linear;sampler.wrapMode[0]=sampler.wrapMode[1]=i?DkWrapMode_ClampToEdge:DkWrapMode_Repeat;}
        dkSamplerDescriptorInitialize(&desc.samplers[slot],&sampler);
    }
    dkImageDescriptorInitialize(&desc.images[32],&r.color.view,true,false);std::memcpy(bytes+4096,&desc,sizeof(desc));
    const char *constant="#version 430\nlayout(location=0) out vec4 color;void main(){color=vec4(1,0,1,1);}";
    {CompileEnvironment e;if(!shader(r,pipeline_stage_vertex,vertex.data(),r.vertex) || !shader(r,pipeline_stage_fragment,constant,r.constant))return -1;}
    for(unsigned pass=0;pass<5;++pass){
        if(!report(false,"BEGIN_REPLAY pass=%u opt=%u\n",pass,pass?pass-1:3))return -1;
        if(pass){CompileEnvironment e;if(!shader(r,pipeline_stage_fragment,fragment.data(),r.fragment,pass-1))return -1;}
        std::memset(bytes+out_offset,0xa5,pixels*4+256);
        dkCmdBufClear(r.commands);dkCmdBufAddMemory(r.commands,r.command_memory,0,65536);
        if(configured){
            dkCmdBufBarrier(r.commands,DkBarrier_Full,DkInvalidateFlags_L2Cache);
            for(unsigned ti=0;ti<2;++ti){auto &t=config.textures[ti];for(unsigned l=0;l<t.chain.count;++l){DkImageView level;dkImageViewDefaults(&level,&r.textures[ti].image);level.mipLevelOffset=l;level.mipLevelCount=1;DkImageRect rect={0,0,0,t.chain.levels[l].width,t.chain.levels[l].height,1};DkCopyBuf src={dkMemBlockGetGpuAddr(t.levels[l]),t.chain.levels[l].pitch,t.chain.levels[l].size};dkCmdBufCopyBufferToImage(r.commands,&src,&level,&rect,0);}}
            DkCopyBuf seed={gpu+initial_offset,config.pitch,config.pitch*config.height};DkImageRect seedrect={0,0,0,width,height,1};dkCmdBufCopyBufferToImage(r.commands,&seed,&r.color.view,&seedrect,0);dkCmdBufBarrier(r.commands,DkBarrier_Full,DkInvalidateFlags_Image|DkInvalidateFlags_L2Cache);
        }
        DkImageView render_view=r.color.view;if(configured&&config.gamma)render_view.format=DkImageFormat_RGBA8_Unorm_sRGB;const DkImageView *view=&render_view;dkCmdBufBindRenderTargets(r.commands,&view,1,nullptr);
        DkRasterizerState raster;dkRasterizerStateDefaults(&raster);raster.cullMode=DkFace_None;
        DkDepthStencilState depth;dkDepthStencilStateDefaults(&depth);depth.depthTestEnable=false;depth.depthWriteEnable=false;depth.stencilTestEnable=false;
        DkColorState color;dkColorStateDefaults(&color);dkColorStateSetBlendEnable(&color,0,false);
        DkColorWriteState write;dkColorWriteStateDefaults(&write);dkColorWriteStateSetMask(&write,0,DkColorMask_RGBA);
        DkMultisampleState ms;dkMultisampleStateDefaults(&ms);
        dkCmdBufBindRasterizerState(r.commands,&raster);dkCmdBufBindDepthStencilState(r.commands,&depth);dkCmdBufBindColorState(r.commands,&color);
        dkCmdBufBindColorWriteState(r.commands,&write);dkCmdBufBindMultisampleState(r.commands,&ms);
        DkViewport vp={0,0,width,height,0,1};DkScissor sc={0,0,width,height};dkCmdBufSetViewports(r.commands,0,&vp,1);dkCmdBufSetScissors(r.commands,0,&sc,1);
        if(!configured)dkCmdBufClearColorFloat(r.commands,0,DkColorMask_RGBA,0,0,0,0);
        DkVtxAttribState attributes[4]{};for(unsigned i=0;i<4;++i){attributes[i].bufferId=0;attributes[i].offset=i*16;attributes[i].size=i==3?DkVtxAttribSize_2x32:DkVtxAttribSize_4x32;attributes[i].type=DkVtxAttribType_Float;}
        DkVtxBufferState buffer={56,0};dkCmdBufBindVtxAttribState(r.commands,attributes,4);dkCmdBufBindVtxBufferState(r.commands,&buffer,1);
        dkCmdBufBindVtxBuffer(r.commands,0,gpu,224);dkCmdBufBindIdxBuffer(r.commands,DkIdxFormat_Uint16,gpu+512);
        dkCmdBufBindStorageBuffer(r.commands,DkStage_Vertex,0,gpu+768,208);
        dkCmdBufBindUniformBuffer(r.commands,DkStage_Vertex,2,gpu+1024,256);dkCmdBufBindUniformBuffer(r.commands,DkStage_Fragment,3,gpu+1280,256);
        dkCmdBufBindImageDescriptorSet(r.commands,gpu+4096,33);dkCmdBufBindSamplerDescriptorSet(r.commands,gpu+4096+sizeof(desc.images),32);
        unsigned slot0=configured?config.textures[0].slot:0,slot1=configured?config.textures[1].slot:15;
        dkCmdBufBindTexture(r.commands,DkStage_Fragment,slot0,dkMakeTextureHandle(slot0,slot0));dkCmdBufBindTexture(r.commands,DkStage_Fragment,slot1,dkMakeTextureHandle(slot1,slot1));
        dkCmdBufBindImage(r.commands,DkStage_Fragment,0,dkMakeImageHandle(32));
        const DkShader *shaders[]={&r.vertex,pass?&r.fragment:&r.constant};dkCmdBufBindShaders(r.commands,DkStageFlag_Vertex|DkStageFlag_Fragment,shaders,2);
        dkCmdBufBarrier(r.commands,DkBarrier_Full,DkInvalidateFlags_Image|DkInvalidateFlags_L2Cache|DkInvalidateFlags_Descriptors);
        dkCmdBufDrawIndexed(r.commands,DkPrimitive_Triangles,3,1,0,0,0);dkCmdBufBarrier(r.commands,DkBarrier_Primitives,DkInvalidateFlags_Image);
        dkCmdBufDrawIndexed(r.commands,DkPrimitive_Triangles,3,1,3,0,0);dkCmdBufBarrier(r.commands,DkBarrier_Full,DkInvalidateFlags_Image);
        DkImageRect rect={0,0,0,width,height,1};DkCopyBuf output={gpu+out_offset,width*4,width*height*4};dkCmdBufCopyImageToBuffer(r.commands,&r.color.view,&rect,&output,0);dkCmdBufBarrier(r.commands,DkBarrier_Full,0);
        if(gpu_error.load())return -1;
        dkQueueSubmitCommands(r.queue,dkCmdBufFinishList(r.commands));r.pending=true;
        DkFence fence{};dkQueueSignalFence(r.queue,&fence,true);dkQueueFlush(r.queue);
        if(dkFenceWait(&fence,5000000000LL)!=DkResult_Success)return -2;
        r.pending=false;if(gpu_error.load())return -1;
        unsigned visible=0,different=0,flipped=0,max_delta=0;
        for(unsigned i=0;i<pixels;++i){const unsigned char *actual=bytes+out_offset+i*4;if(actual[0]||actual[1]||actual[2]||actual[3])++visible;
            unsigned fi=(height-1-i/width)*width+i%width;
            for(unsigned j=0;j<4;++j){unsigned char expected=(unsigned char)reference[i*4+j];different+=actual[j]!=expected;flipped+=actual[j]!=(unsigned char)reference[fi*4+j];max_delta=std::max(max_delta,(unsigned)std::abs(int(actual[j])-int(expected)));}
        }
        for(unsigned i=0;i<256;++i)if(bytes[out_offset+pixels*4+i]!=0xa5)return -1;
        char name[256];std::snprintf(name,sizeof(name),VITA2HOS_ROOT_PATH "/native-replay/result-%u.rgba",pass);FILE *f=std::fopen(name,"wb");if(!f)return -1;
        bool ok=std::fwrite(bytes+out_offset,1,pixels*4,f)==pixels*4;if(std::fclose(f))ok=false;if(!ok)return -1;
        if(!report(false,"RESULT pass=%u opt=%u visible=%u byte_mismatches=%u flipped_byte_mismatches=%u max_delta=%u guards=1\n",pass,pass?pass-1:3,visible,different,flipped,max_delta))return -1;
    }
    return 1;
}

extern "C" int gxm_shader_math_probe(void)
{
    FILE *flag=std::fopen(FLAG,"rb");if(!flag)return 0;
    char setting[16]={0};size_t length=std::fread(setting,1,sizeof(setting)-1,flag);bool read_error=std::ferror(flag)!=0;
    if(std::fclose(flag) || read_error)return -1;
    math_optimization=3;
    constexpr char prefix[]="opt=";constexpr size_t prefix_length=sizeof(prefix)-1;
    if(length>=prefix_length && !std::memcmp(setting,prefix,prefix_length)){
        if(length==prefix_length || setting[prefix_length]<'0' || setting[prefix_length]>'3')return -1;
        math_optimization=(unsigned)(setting[prefix_length]-'0');
    }
    if(!report(true,"NATIVE_SHADER_REPLAY replay_config_v1 opt_setting=%u\n",math_optimization))return -1;
    Resources r;int result=run(r);
    if(result==-2 || r.pending)return -2;
    if(r.commands)dkCmdBufDestroy(r.commands);
    if(r.queue)dkQueueDestroy(r.queue);
    if(r.texture_staging)gxm_texture_staging_release(&r.texture_staging);
    for(auto &t:r.textures)dk_surface_destroy(&t);
    dk_surface_destroy(&r.color);gxm_shader_code_clear(&r.code);
    if(r.data)dkMemBlockDestroy(r.data);
    if(r.command_memory)dkMemBlockDestroy(r.command_memory);
    if(r.device)dkDeviceDestroy(r.device);
    if(result<0){(void)report(false,"FAIL\n");return -1;}
    return report(false,"COMPLETE replay; comparisons in RESULT rows, not an equivalence PASS\n")?1:-1;
}
