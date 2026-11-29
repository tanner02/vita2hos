#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include "guest_memory_host.c"
#include "video_memory_stubs.h"
#include "../../source/modules/SceVideodec.c"
#include "../../source/module.c"
#include "../../source/video_frame.c"
static unsigned trace_records;
void media_probe_record(const char *format,...)
{
    char line[256];va_list args;va_start(args,format);assert(vsnprintf(line,sizeof(line),format,args)>0);va_end(args);
    if(strstr(line,"AVC_API_RESULT op=2 "))++trace_records;
}
void log_printf(const char *format,...) { (void)format; }
int main(void)
{
    SceAvcdecQueryDecoderInfo query={960,544,4};
    struct { uint32_t a; SceAvcdecDecoderInfo info; uint32_t b; } output={0x12345678,{0},0x87654321};
    for(unsigned i=0;i<200;++i)assert(!sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&output.info));
    assert(trace_records==4);query.horizontal=0;uint32_t saved=output.info.frameMemSize;
    for(unsigned i=0;i<200;++i)assert(sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&output.info)==AERR(UNSUPPORT_IMAGE_SIZE) && output.info.frameMemSize==saved);
    assert(trace_records==5);query.horizontal=960;
    assert(!sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&output.info));
    assert(output.a==0x12345678 && output.b==0x87654321 && output.info.frameMemSize==960*544*6);
    SceVideodecQueryInitInfoHwAvcdec init={sizeof(init),960,544,4,1};
    assert(sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC,&init)==VERR(NOT_INITIALIZE));
    assert(!initialized);
    SceVideodecQueryInitInfo legacy={.hwAvc=init};uint32_t untouched=0x12345678;
    assert(sceVideodecQueryMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&legacy,&untouched)==VERR(NOT_INITIALIZE));
    assert(untouched==0x12345678);
    SceVideodecMemoryInfo descriptor={{0x11,0x22,0x33},NULL,0},descriptor_before=descriptor;
    assert(sceVideodecInitLibraryWithUnmapMem(SCE_VIDEODEC_TYPE_HW_AVCDEC,&descriptor,&legacy)==VERR(NOT_INITIALIZE));
    assert(!memcmp(&descriptor,&descriptor_before,sizeof(descriptor)));
    assert(module_get_func_export(0x163c3727,0x6731bb2d)==(void *)sceVideodecQueryMemSize);
    assert(module_get_func_export(0x163c3727,0x230a78ff)==(void *)sceVideodecInitLibraryWithUnmapMem);
    query.horizontal=0; uint32_t before=output.info.frameMemSize;
    assert(sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&output.info)==AERR(UNSUPPORT_IMAGE_SIZE) && output.info.frameMemSize==before);
    init.size=0;
    assert(sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC,&init)==VERR(INVALID_ARGUMENT_SIZE));
    assert(sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC)==VERR(NOT_INITIALIZE));
    SceVideodec_finish(); SceVideodec_finish();
    assert(module_get_func_export(0x163c3727,0x8a0e359e)==(const void *)sceAvcdecDeleteDecoder);
    puts("Disabled video provider: PASS"); return 0;
}
