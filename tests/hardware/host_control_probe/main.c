#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/types.h>
static volatile unsigned busy;
int module_start(SceSize args,void *argp)
{
    (void)args;(void)argp;
    static const char report[]="host_control_busy_probe v1\nREADY guest_busy_loop\n";
    SceUID fd=sceIoOpen("/vita2hos/host-control-probe.txt",SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);
    if(fd<0)return -1;
    int result=sceIoWrite(fd,report,sizeof(report)-1);sceIoClose(fd);
    if(result!=(int)sizeof(report)-1)return -1;
#ifdef RETURN_AFTER_READY
    sceKernelExitProcess(0);
#endif
    for(;;) {++busy;__asm__ volatile("":::"memory");}
}
