/* Owned public thread fixture: the two spin bodies make no HLE calls. */
#include <stdint.h>
#include <stddef.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#define REPORT "app0:/thread-request-fixture-v1.txt"
static volatile uint32_t stop, counter_one, counter_two;
static unsigned failed, io_failed, length;
static char line[192];
static void put(char c){if(length<sizeof(line))line[length++]=c;else io_failed=1;}
static void text(const char *s){while(*s)put(*s++);}
static void hex(uint32_t v){for(unsigned i=0;i<8;++i)put("0123456789abcdef"[(v>>(28-4*i))&15]);}
static int emit(int fresh)
{
    put('\n');if(io_failed)return 0;
    int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|(fresh?SCE_O_TRUNC:SCE_O_APPEND),0666);
    if(fd<0){io_failed=1;return 0;}
    int n=sceIoWrite(fd,line,length),r=sceIoClose(fd);
    if(n!=(int)length||r<0)io_failed=1;
    return !io_failed;
}
static int check(int okay,const char *tag,uint32_t value)
{
    length=0;text(okay?"PASS ":"FAIL ");text(tag);text(" 0x");hex(value);
    if(!okay)failed=1;
    return emit(0)&&okay;
}
static void park(void){for(;;)sceKernelDelayThread(1000000);}
__attribute__((noinline,used)) int spin_one(SceSize args,void *argp)
{
    (void)args;(void)argp;
    while(!stop){if(counter_one!=UINT32_MAX)++counter_one;}
    return 0;
}
__attribute__((noinline,used)) int spin_two(SceSize args,void *argp)
{
    (void)args;(void)argp;
    while(!stop){if(counter_two!=UINT32_MAX)++counter_two;}
    return 0;
}
static int metadata(const char *name,int uid,uintptr_t spin)
{
    length=0;text("WORKER ");text(name);text(" uid=0x");hex((uint32_t)uid);
    text(" spin=0x");hex((uint32_t)spin);return emit(0);
}
int module_start(SceSize args,void *argp)
{
    (void)args;(void)argp;
    int ids[2]={-1,-1};unsigned started[2]={0,0};
    const char *create_tags[2]={"create_one","create_two"};
    const char *start_tags[2]={"start_one","start_two"};
    const char *wait_tags[2]={"wait_one","wait_two"};
    const char *delete_tags[2]={"delete_one","delete_two"};
    SceKernelThreadEntry entries[2]={spin_one,spin_two};
    const char *names[2]={"one","two"};
    length=0;text("thread-request-fixture-v1");if(!emit(1))goto cleanup;
    for(unsigned i=0;i<2;++i){
        ids[i]=sceKernelCreateThread(names[i],entries[i],0x10000100,16384,0,0,NULL);
        if(!check(ids[i]>0,create_tags[i],(uint32_t)ids[i]))goto cleanup;
        int r=sceKernelStartThread(ids[i],0,NULL);if(!r)started[i]=1;
        if(!check(r==0,start_tags[i],(uint32_t)r))goto cleanup;
    }
    for(unsigned i=0;i<2;++i)if(!metadata(names[i],ids[i],(uintptr_t)entries[i]))goto cleanup;
    {int r=sceKernelDelayThread(40000000);check(r==0,"sampling_window",(uint32_t)r);}
cleanup:
    stop=1;
    for(unsigned i=0;i<2;++i)if(started[i]){
        int status=-1;unsigned timeout=5000000;
        int r=sceKernelWaitThreadEnd(ids[i],&status,&timeout);
        if(!check(r==0&&status==0,wait_tags[i],(uint32_t)(r?r:status)))park();
        started[i]=0;
    }
    for(unsigned i=0;i<2;++i)if(ids[i]>0){
        int r=sceKernelDeleteThread(ids[i]);
        if(!check(r==0,delete_tags[i],(uint32_t)r))park();
        ids[i]=-1;
    }
    check(counter_one>0,"progress_one",counter_one);
    check(counter_two>0,"progress_two",counter_two);
    if(!failed&&!io_failed){check(1,"cleanup",0);if(!io_failed)check(1,"complete",0);}
    int status=failed||io_failed?1:0;sceKernelExitProcess(status);return status;
}
