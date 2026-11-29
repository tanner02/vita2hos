#define _GNU_SOURCE
#ifndef TEST_THREADED_MUTEX
#define TEST_THREADED_MUTEX
#endif
#define VITA2HOS_PROBE_HOST
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include "guest_memory_host.c"
#include "codec_memory_low.h"
#include "../../source/modules/SceAudiodec.c"
#include "../../source/module.c"
static char report_bytes[65536];static unsigned report_length;static int exit_status=-999;
bool media_probe_active(void){return false;}
void media_probe_record(const char *format,...){(void)format;}
void log_printf(const char *format,...){(void)format;}
SceUID sceIoOpen(const char *path,int flags,SceMode mode)
{
    (void)mode;assert(!strcmp(path,"app0:/audiodec-aac-probe-v1.txt"));
    if(flags&SCE_O_TRUNC)report_length=0;
    return 3;
}
int sceIoClose(SceUID fd){assert(fd==3);return 0;}
SceSSize sceIoWrite(SceUID fd,const void *data,SceSize size)
{assert(fd==3 && size<=sizeof(report_bytes)-report_length);memcpy(report_bytes+report_length,data,size);report_length+=size;return (SceSSize)size;}
int sceKernelExitProcess(int code){exit_status=code;return 0;}
#include "../hardware/audiodec_aac_probe/main.c"
int main(int argc,char **argv)
{
    assert(argc==2 && !SceSysmem_init(NULL) && !SceCodecEngine_init());
    int result=module_start(0,NULL);
    if(result || exit_status)fwrite(report_bytes,1,report_length,stderr);
    assert(!result && !exit_status);SceAudiodec_finish();
    assert(!SceCodecEngine_finish() && !SceSysmem_finish() && !atomic_load(&codec_test_mappings) && !low_mapping.raw);
    FILE *out=fopen(argv[1],"wb");assert(out && fwrite(report_bytes,1,report_length,out)==report_length && !fclose(out));
    puts("Owned native AAC probe host source model: PASS");return 0;
}
