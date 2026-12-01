#include <switch.h>
#include <deko3d.h>
#include <uam/compiler_iface.h>
/* Mesa and the runtime logger use the same local macro names. */
#undef MIN2
#undef MAX2
#undef UNUSED
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <atomic>
#include <array>
#include "config.h"
#include "log.h"
#include "uam_memory_writer.h"
#include "uam_dksh.h"
#include "gxm/shader_math_probe.h"
#include "gxm/bc3_probe.h"
extern "C" {
#include "gxm/shader_code.h"
#include "gxm/render_surface.h"
}

#define FLAG VITA2HOS_ROOT_PATH "/shader-math-probe.enabled"
#define REPORT VITA2HOS_ROOT_PATH "/shader-math-probe-v1.txt"
static constexpr uint32_t packed[8]={0x00003c00,0x3c000000,0x38003400,0x00003400,
                                   0x3c003c00,0x80003c00,0x00000000,0x3c003800};
static constexpr unsigned values[8][2]={{16,0},{0,16},{4,8},{4,0},{16,16},{16,0},{0,0},{8,16}};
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
    dk_surface_t color{};DkShader vertex{},fragment{},constant{};bool pending=false;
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
static uint32_t fraction_bits(unsigned value)
{
    switch(value){case 0:return 0;case 4:return 0x3e800000;case 6:return 0x3ec00000;
        case 8:return 0x3f000000;case 9:return 0x3f100000;case 10:return 0x3f200000;
        case 12:return 0x3f400000;case 16:return 0x3f800000;default:return UINT32_MAX;}
}
static std::array<uint32_t,4> expected(unsigned mode,unsigned index)
{
    unsigned red=values[index][0],green=values[index][1];
    if(mode==2){red=4+red/2;green=8+green/4;}
    uint32_t green_bits=mode!=2 && (packed[index]>>16)==0x8000?0x80000000:fraction_bits(green);
    return {fraction_bits(red),green_bits,mode==1?0x3f800000U:0U,mode==1?0U:0x3f800000U};
}
static int run(Resources &r)
{
    gpu_error.store(false);
    DkDeviceMaker device;dkDeviceMakerDefaults(&device);device.flags=DkDeviceFlags_YAxisPointsDown;device.cbDebug=debug;
    r.device=dkDeviceCreate(&device);if(!r.device)return -1;
    DkQueueMaker queue;dkQueueMakerDefaults(&queue,r.device);queue.flags=DkQueueFlags_Graphics;
    r.queue=dkQueueCreate(&queue);if(!r.queue)return -1;
    const char *vertex="#version 430\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.0-1.0,0,1);}";
    const char *constant="#version 430\nlayout(location=0) out vec4 color;void main(){color=vec4(1,0,1,1);}";
    const char *fragment=R"GLSL(#version 430
layout(std430,binding=0) readonly buffer Inputs {uint mode;uint words[8];} input_data;
layout(std430,binding=1) writeonly buffer Results {uvec4 values[8];} result_data;
layout(location=0) out vec4 color;
vec2 unpack2xF16(float x){return unpackHalf2x16(floatBitsToUint(x));}
float pack2xF16(vec2 x){return uintBitsToFloat(packHalf2x16(x));}
void main(){
    vec4 pa[1];pa[0]=vec4(uintBitsToFloat(input_data.words[int(gl_FragCoord.x)]),0,0,0);
    vec2 xy=unpack2xF16(pa[0].x);
    vec4 value;
    if(input_data.mode==1u){pa[0].y=2.1523944412029190209388486399333e-41;value=vec4(xy,unpack2xF16(pa[0].y));}
    else if(input_data.mode==2u){pa[0].y=pack2xF16(xy*vec2(.5,.25)+vec2(.25,.5));value=vec4(unpack2xF16(pa[0].y),0,1);}
    else value=vec4(xy,0,1);
    result_data.values[int(gl_FragCoord.x)]=floatBitsToUint(value);color=vec4(0,1,0,1);
})GLSL";
    uint32_t original=fpscr();bool compiled;
    {CompileEnvironment environment;compiled=shader(r,pipeline_stage_vertex,vertex,r.vertex) && shader(r,pipeline_stage_fragment,fragment,r.fragment,math_optimization) && shader(r,pipeline_stage_fragment,constant,r.constant);}
    uint32_t restored=fpscr();
    if(!compiled || original!=restored || !report(false,"FP original=%08" PRIx32 " restored=%08" PRIx32 " compile_fz=0 compile_round=nearest\n",original,restored))return -1;
    if(!dk_surface_create(r.device,&r.color,8,1,DkImageFormat_RGBA8_Unorm,DkImageFlags_UsageRender|DkImageFlags_Usage2DEngine))return -1;
    r.command_memory=memory(r.device,65536);r.data=memory(r.device,4096);
    if(!r.command_memory || !r.data || !dkMemBlockGetCpuAddr(r.data))return -1;
    DkCmdBufMaker commands;dkCmdBufMakerDefaults(&commands,r.device);r.commands=dkCmdBufCreate(&commands);
    if(!r.commands)return -1;
    auto *bytes=static_cast<unsigned char *>(dkMemBlockGetCpuAddr(r.data));
    if(!report(false,"MEM input=%016" PRIx64 " result=%016" PRIx64 "\n",dkMemBlockGetGpuAddr(r.data),dkMemBlockGetGpuAddr(r.data)+512))return -1;
    for(unsigned pass=0;pass<5;++pass){
        bool baseline=pass<2;unsigned mode=baseline?0:pass-2;
        if(!report(false,"BEGIN pass=%u\n",pass))return -1;
        std::memset(bytes,0xa5,4096);std::memcpy(bytes,&mode,4);std::memcpy(bytes+4,packed,sizeof(packed));
        dkCmdBufClear(r.commands);dkCmdBufAddMemory(r.commands,r.command_memory,0,65536);
        const DkImageView *view=&r.color.view;dkCmdBufBindRenderTargets(r.commands,&view,1,nullptr);
        DkRasterizerState raster;dkRasterizerStateDefaults(&raster);raster.cullMode=DkFace_None;
        DkDepthStencilState depth;dkDepthStencilStateDefaults(&depth);depth.depthTestEnable=false;depth.depthWriteEnable=false;depth.stencilTestEnable=false;
        DkColorState color;dkColorStateDefaults(&color);dkColorStateSetBlendEnable(&color,0,false);
        DkColorWriteState write;dkColorWriteStateDefaults(&write);dkColorWriteStateSetMask(&write,0,DkColorMask_RGBA);
        DkMultisampleState multisample;dkMultisampleStateDefaults(&multisample);
        dkCmdBufBindRasterizerState(r.commands,&raster);dkCmdBufBindDepthStencilState(r.commands,&depth);
        dkCmdBufBindColorState(r.commands,&color);dkCmdBufBindColorWriteState(r.commands,&write);dkCmdBufBindMultisampleState(r.commands,&multisample);
        DkViewport viewport={0,0,8,1,0,1};DkScissor scissor={0,0,8,1};
        dkCmdBufSetViewports(r.commands,0,&viewport,1);dkCmdBufSetScissors(r.commands,0,&scissor,1);
        dkCmdBufClearColorFloat(r.commands,0,DkColorMask_RGBA,pass==0?1:0,0,pass==0?1:0,1);
        const DkShader *shaders[]={&r.vertex,baseline?&r.constant:&r.fragment};
        if(pass)dkCmdBufBindShaders(r.commands,DkStageFlag_Vertex|DkStageFlag_Fragment,shaders,2);
        if(!baseline){
            dkCmdBufBindStorageBuffer(r.commands,DkStage_Fragment,0,dkMemBlockGetGpuAddr(r.data),36);
            dkCmdBufBindStorageBuffer(r.commands,DkStage_Fragment,1,dkMemBlockGetGpuAddr(r.data)+512,128);
        }
        dkCmdBufBarrier(r.commands,DkBarrier_Full,DkInvalidateFlags_L2Cache);
        if(pass)dkCmdBufDraw(r.commands,DkPrimitive_Triangles,3,1,0,0);
        DkImageRect rect={0,0,0,8,1,1};DkCopyBuf output={dkMemBlockGetGpuAddr(r.data)+256,64,64};
        dkCmdBufBarrier(r.commands,DkBarrier_Full,0);dkCmdBufCopyImageToBuffer(r.commands,&r.color.view,&rect,&output,0);
        dkCmdBufBarrier(r.commands,DkBarrier_Full,0);
        if(gpu_error.load()){(void)report(false,"ERROR before_submit pass=%u\n",pass);return -1;}
        dkQueueSubmitCommands(r.queue,dkCmdBufFinishList(r.commands));r.pending=true;
        DkFence fence{};dkQueueSignalFence(r.queue,&fence,true);
        dkQueueFlush(r.queue);
        DkResult waited=dkFenceWait(&fence,5000000000LL);
        if(waited!=DkResult_Success){LOG("SHADER_MATH_FENCE pass=%u result=%d queue_error=%u",pass,(int)waited,(unsigned)dkQueueIsInErrorState(r.queue));return -2;}
        r.pending=false;
        for(unsigned i=64;i<4096;++i)if((i<256 || i>=320) && (i<512 || i>=640) && bytes[i]!=0xa5){
            (void)report(false,"ERROR guard pass=%u offset=%u actual=%02x\n",pass,i,(unsigned)bytes[i]);return -1;
        }
        for(unsigned i=0;i<8;++i){
            uint32_t grid;std::memcpy(&grid,bytes+256+i*4,4);uint32_t wanted_grid=baseline?0xffff00ffU:0xff00ff00U;
            if(grid!=wanted_grid){(void)report(false,"ERROR grid pass=%u pixel=%u expected=%08" PRIx32 " actual=%08" PRIx32 "\n",pass,i,wanted_grid,grid);return -1;}
            if(baseline)continue;
            std::array<uint32_t,4> actual;std::memcpy(actual.data(),bytes+512+i*16,16);auto wanted=expected(mode,i);
            if(!report(false,"VALUE mode=%u index=%u packed=%08" PRIx32 " grid=%08" PRIx32 " expected=%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 " actual=%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 ",%08" PRIx32 "\n",mode,i,packed[i],grid,wanted[0],wanted[1],wanted[2],wanted[3],actual[0],actual[1],actual[2],actual[3]) || actual!=wanted)return -1;
        }
        if(baseline){if(!report(false,"BASELINE pass=%u pixels=8 rgba=ffff00ff guards=1\n",pass))return -1;}
        else if(!report(false,"GUARDS mode=%u pass=1\n",mode))return -1;
    }
    return 1;
}
extern "C" int gxm_shader_math_probe(void)
{
    FILE *flag=std::fopen(FLAG,"rb");if(!flag)return 0;
    char setting[16]={0};size_t length=std::fread(setting,1,sizeof(setting)-1,flag);bool read_error=std::ferror(flag)!=0;
    if(std::fclose(flag) || read_error)return -1;
    if((length==3&&!std::memcmp(setting,"bc3",3)) ||
       (length==4&&!std::memcmp(setting,"bc3\n",4)))
        return gxm_bc3_probe();
    math_optimization=3;
    constexpr char prefix[]="opt=";constexpr size_t prefix_length=sizeof(prefix)-1;
    if(length>=prefix_length && !std::memcmp(setting,prefix,prefix_length)){
        if(length==prefix_length || setting[prefix_length]<'0' || setting[prefix_length]>'3')return -1;
        math_optimization=(unsigned)(setting[prefix_length]-'0');
    }
    if(!report(true,"shader-math-probe-v1 modes=3 pixels=24 baselines=2 opt=%u\n",math_optimization))return -1;
    Resources r;int result=run(r);
    if(result==-2 || r.pending)return -2;
    if(r.commands)dkCmdBufDestroy(r.commands);
    if(r.queue)dkQueueDestroy(r.queue);
    dk_surface_destroy(&r.color);gxm_shader_code_clear(&r.code);
    if(r.data)dkMemBlockDestroy(r.data);
    if(r.command_memory)dkMemBlockDestroy(r.command_memory);
    if(r.device)dkDeviceDestroy(r.device);
    if(result<0){(void)report(false,"FAIL\n");return -1;}
    return report(false,"PASS complete modes=3 pixels=24 guards=3 baselines=2\n")?1:-1;
}
