/* Owned guest: host may inject Switch B / PLUS; unrelated input is allowed. */
#include <stdint.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>

#define REPORT "app0:/controller-probe-v1.txt"
#define PHASE_LIMIT 1200
static char line[160];
static unsigned length,passes,total_samples,failed,write_failed;
static uint64_t last_timestamp;
static void text(const char *s) {while(*s)line[length++]=*s++;}
static void hex(uint64_t value,unsigned digits)
{while(digits) {--digits;line[length++]="0123456789abcdef"[(value>>(digits*4))&15];}}
static int emit(int fresh)
{
    line[length++]='\n';
    SceUID fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|(fresh?SCE_O_TRUNC:SCE_O_APPEND),0666);
    if(fd<0) {write_failed=1;return 0;}
    int written=sceIoWrite(fd,line,length),closed=sceIoClose(fd);
    if(written!=(int)length || closed<0) {write_failed=1;return 0;}
    return 1;
}
static int record(int okay,const char *tag,uint32_t value)
{
    length=0;text(okay?"PASS ":"FAIL ");text(tag);text(" 0x");hex(value,8);
    if(okay)++passes;else failed=1;
    return emit(0) && okay;
}
static int phase(const char *wait,const char *pass,unsigned bit,int pressed)
{
    length=0;text("WAIT ");text(wait);if(!emit(0))return 0;
    for(unsigned n=1;n<=PHASE_LIMIT;++n) {
        SceCtrlData data;
        int result=sceCtrlReadBufferPositive(0,&data,1);
        if(result!=1)return record(0,"read_count",(uint32_t)result);
        ++total_samples;
        if(data.timeStamp<=last_timestamp)return record(0,"sample_timestamp",n);
        last_timestamp=data.timeStamp;
        if(((data.buttons&bit)!=0)==pressed) {
            length=0;text("PASS ");text(pass);text(" samples=");hex(n,8);
            text(" timestamp=");hex(data.timeStamp,16);text(" buttons=");hex(data.buttons,8);
            ++passes;return emit(0);
        }
    }
    return record(0,wait,PHASE_LIMIT);
}
int module_start(SceSize args,void *argp)
{
    (void)args;(void)argp;
    length=0;text("controller-probe-v1");
    if(!emit(1)) {sceKernelExitProcess(1);return 1;}
    SceCtrlPadInputMode mode=SCE_CTRL_MODE_ANALOG_WIDE;
    int changed=0,result=sceCtrlGetSamplingMode(&mode);
    if(!record(result==0 && mode==SCE_CTRL_MODE_DIGITAL,"default_digital",
               result?(uint32_t)result:(uint32_t)mode))goto done;
    result=sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG_WIDE);
    changed=result>=0;
    if(!record(result==SCE_CTRL_MODE_DIGITAL,"set_analog_wide",(uint32_t)result))goto done;
    result=sceCtrlGetSamplingMode(&mode);
    if(!record(result==0 && mode==SCE_CTRL_MODE_ANALOG_WIDE,"get_analog_wide",
               result?(uint32_t)result:(uint32_t)mode))goto done;
    if(!phase("cross","cross_seen",SCE_CTRL_CROSS,1) ||
       !phase("cross_release","cross_released",SCE_CTRL_CROSS,0) ||
       !phase("start","start_seen",SCE_CTRL_START,1) ||
       !phase("start_release","start_released",SCE_CTRL_START,0))failed=1;
done:
    if(changed) {
        result=sceCtrlSetSamplingMode(SCE_CTRL_MODE_DIGITAL);
        record(result==SCE_CTRL_MODE_ANALOG_WIDE,"restore_sampling",(uint32_t)result);
        result=sceCtrlGetSamplingMode(&mode);
        record(result==0 && mode==SCE_CTRL_MODE_DIGITAL,"restored_digital",
               result?(uint32_t)result:(uint32_t)mode);
    }
    if(!failed && !write_failed) {
        record(1,"cleanup",0);
        length=0;text("PASS complete passes=");hex(passes+1,8);
        text(" phases=");hex(4,8);text(" samples=");hex(total_samples,8);emit(0);
    }
    int status=(failed || write_failed)?1:0;
    sceKernelExitProcess(status);return status;
}
