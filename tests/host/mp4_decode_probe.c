#define _GNU_SOURCE
#define TEST_THREADED_MUTEX
#define VITA2HOS_PROBE_HOST
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "guest_memory_host.c"
#ifdef MP4_LEGACY_MEMORY_PROBE
#include "codec_memory_host.h"
#else
#include "video_memory_stubs.h"
#endif
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_input.c"
#include "../../source/mp4_avc.c"
#include "../../source/mp4_audio.c"
#include "../../source/mp4_time.c"
#include "../../source/mp4_session.c"
#include "../../source/modules/SceMp4.c"
#define next_handle video_next_handle
#define decoder video_provider_state
#include "../../source/modules/SceVideodec.c"
#undef decoder
#undef next_handle
#include "../../source/module.c"
static char report_bytes[32768];static unsigned report_length;static int exit_status=-999;
bool media_probe_active(void){return false;}
void media_probe_focus_current_thread(void){}
void media_probe_record(const char *format,...){(void)format;}
void log_printf(const char *format,...){(void)format;}
SceUID sceIoOpen(const char *path,int flags,SceMode mode)
{
    (void)mode;
#ifdef MP4_LEGACY_MEMORY_PROBE
    assert(!strcmp(path,"app0:/mp4-decode-probe-v3.txt"));
#elif defined(MP4_TRACE_INFO_PROBE)
    assert(!strcmp(path,"app0:/mp4-decode-probe-v2.txt"));
#else
    assert(!strcmp(path,"app0:/mp4-decode-probe-v1.txt"));
#endif
    if(flags&SCE_O_TRUNC)report_length=0;
    return 3;
}
int sceIoClose(SceUID fd){assert(fd==3);return 0;}
SceSSize sceIoWrite(SceUID fd,const void *data,SceSize size)
{
    assert(fd==3 && size<=sizeof(report_bytes)-report_length);memcpy(report_bytes+report_length,data,size);report_length+=size;return (SceSSize)size;
}
int sceIoPread(SceUID fd,void *data,SceSize size,SceOff offset){(void)fd;(void)data;(void)size;(void)offset;assert(0);return -1;}
int sceIoGetstatByFd(SceUID fd,SceIoStat *out){(void)fd;(void)out;assert(0);return -1;}
int sceKernelExitProcess(int status){exit_status=status;return 0;}
#include "../hardware/mp4_decode_probe/main.c"
int main(int argc,char **argv)
{
    assert(argc==2);
#ifdef MP4_LEGACY_MEMORY_PROBE
    assert(!SceSysmem_init(NULL) && !SceCodecEngine_init());
#endif
    int result=module_start(0,NULL);
    if(result || exit_status)fwrite(report_bytes,1,report_length,stderr);
    assert(!result && !exit_status && !SceMp4_finish());
#ifdef MP4_LEGACY_MEMORY_PROBE
    SceVideodec_finish();
    assert(!SceCodecEngine_finish() && !SceSysmem_finish() && !atomic_load(&codec_test_mappings));
#endif
    FILE *out=fopen(argv[1],"wb");assert(out && fwrite(report_bytes,1,report_length,out)==report_length && !fclose(out));
    puts("Owned MP4-to-AVC pipeline host source model: PASS");return 0;
}
