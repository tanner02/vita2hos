#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../../source/modules/SceVideodec.c"
#include "../../source/module.c"
#include "../../source/video_frame.c"
void log_printf(const char *format,...) { (void)format; }
int main(void)
{
    SceAvcdecQueryDecoderInfo query={960,544,4};
    struct { uint32_t a; SceAvcdecDecoderInfo info; uint32_t b; } output={0x12345678,{0},0x87654321};
    assert(!sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&output.info));
    assert(output.a==0x12345678 && output.b==0x87654321 && output.info.frameMemSize==960*544*6);
    SceVideodecQueryInitInfoHwAvcdec init={sizeof(init),960,544,4,1};
    assert(sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC,&init)==VERR(NOT_INITIALIZE));
    assert(!initialized);
    query.horizontal=0; uint32_t before=output.info.frameMemSize;
    assert(sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&output.info)==AERR(UNSUPPORT_IMAGE_SIZE) && output.info.frameMemSize==before);
    init.size=0;
    assert(sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC,&init)==VERR(INVALID_ARGUMENT_SIZE));
    assert(sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC)==VERR(NOT_INITIALIZE));
    SceVideodec_finish(); SceVideodec_finish();
    assert(module_get_func_export(0x163c3727,0x8a0e359e)==(const void *)sceAvcdecDeleteDecoder);
    puts("Disabled video provider: PASS"); return 0;
}
