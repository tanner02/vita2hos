#define _POSIX_C_SOURCE 200809L
#define VITA2HOS_PROBE_HOST
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <psp2/io/fcntl.h>
static char report_data[16384];
static unsigned report_size;
static int exit_status=-999;
SceUID sceIoOpen(const char *path,int flags,SceMode mode)
{
    (void)mode; assert(!strcmp(path,"app0:/videodec-probe-v1.txt"));
    if(flags&SCE_O_TRUNC)report_size=0;
    return 3;
}
int sceIoClose(SceUID fd) { assert(fd==3); return 0; }
SceSSize sceIoWrite(SceUID fd,const void *data,SceSize size)
{
    assert(fd==3 && size<=sizeof(report_data)-report_size);
    memcpy(report_data+report_size,data,size); report_size+=size; return (SceSSize)size;
}
int sceKernelExitProcess(int status) { exit_status=status; return 0; }
#include "../hardware/videodec_probe/main.c"
int main(int argc,char **argv)
{
    assert(argc==2); int result=module_start(0,NULL);
    if(result || exit_status)fwrite(report_data,1,report_size,stderr);
    assert(!result && !exit_status);
    FILE *file=fopen(argv[1],"wb"); assert(file && fwrite(report_data,1,report_size,file)==report_size && !fclose(file));
    puts("Owned video probe host source model: PASS"); return 0;
}
