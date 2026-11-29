/* Owned public Vita API lifecycle fixture. No network peers or PSN success. */
#include <stdint.h>
#include <stddef.h>
#include <psp2/netcheck_dialog.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#define REPORT "app0:/netcheck-dialog-probe-v1.txt"
_Static_assert(sizeof(SceNetCheckDialogParam)==224,"parameter ABI");
_Static_assert(offsetof(SceNetCheckDialogParam,mode)==80,"mode ABI");
_Static_assert(sizeof(SceNetCheckDialogResult)==132,"result ABI");
static unsigned failed,io_failed,passes,length,active;
static char line[160];
/* The SDK inline initializer calls this; keep the fixture self-contained. */
void *sceClibMemset(void *dst,int value,SceSize size)
{volatile unsigned char *p=dst;for(SceSize i=0;i<size;++i)p[i]=(unsigned char)value;return dst;}
static void fill(void *dst,unsigned char value,size_t size)
{volatile unsigned char *p=dst;for(size_t i=0;i<size;++i)p[i]=value;}
static int all(const void *src,unsigned char value,size_t size)
{const unsigned char *p=src;for(size_t i=0;i<size;++i)if(p[i]!=value)return 0;return 1;}
static void text(const char *s){while(*s)line[length++]=*s++;}
static void hex(uint32_t v){for(unsigned i=0;i<8;++i)line[length++]="0123456789abcdef"[(v>>(28-4*i))&15];}
static int emit(int fresh)
{
    line[length++]='\n';int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|(fresh?SCE_O_TRUNC:SCE_O_APPEND),0666);
    if(fd<0){io_failed=1;return 0;}int n=sceIoWrite(fd,line,length),r=sceIoClose(fd);
    if(n!=(int)length||r<0){io_failed=1;return 0;}return 1;
}
static int check(int okay,const char *tag,uint32_t value)
{length=0;text(okay?"PASS ":"FAIL ");text(tag);text(" 0x");hex(value);if(okay)++passes;else failed=1;return emit(0)&&okay;}
#define REQUIRE(c,t,v) do{if(!check((c),(t),(uint32_t)(v)))goto cleanup;}while(0)
typedef struct {unsigned char before[16];SceNetCheckDialogResult result;unsigned char after[16];} Box;
_Static_assert(offsetof(Box,result)==16&&offsetof(Box,after)==148&&sizeof(Box)==164,"guard ABI");
static int guards(const Box *b){return all(b->before,0xa5,16)&&all(b->after,0xa5,16);}
static int unchanged(const Box *b){return all(b,0xa5,sizeof(*b));}
static int aborted(const Box *b)
{return guards(b)&&b->result.result==SCE_COMMON_DIALOG_RESULT_ABORTED&&b->result.psnModeSucceeded==0&&all(b->result.reserved,0,124);}
int module_start(SceSize args,void *argp)
{
    (void)args;(void)argp;int r=0;Box box;SceNetCheckDialogParam param;
    length=0;text("netcheck-dialog-probe-v1");if(!emit(1))goto cleanup;
    r=sceNetCheckDialogGetStatus();REQUIRE(r==SCE_COMMON_DIALOG_STATUS_NONE,"initial_none",r);
    fill(&box,0xa5,sizeof(box));r=sceNetCheckDialogGetResult(&box.result);
    REQUIRE((uint32_t)r==0x80020411u&&unchanged(&box),"idle_result_unchanged",r);
    r=sceNetCheckDialogAbort();REQUIRE((uint32_t)r==0x80020411u,"idle_abort",r);
    r=sceNetCheckDialogTerm();REQUIRE((uint32_t)r==0x80020411u,"idle_term",r);
    r=sceNetCheckDialogInit(NULL);REQUIRE((uint32_t)r==0x80020402u,"null_init",r);
    sceNetCheckDialogParamInit(&param);param.mode=SCE_NETCHECK_DIALOG_MODE_INVALID;
    r=sceNetCheckDialogInit(&param);REQUIRE((uint32_t)r==0x80100c02u,"invalid_mode",r);
    r=sceNetCheckDialogGetStatus();REQUIRE(r==0,"invalid_keeps_none",r);
    sceNetCheckDialogParamInit(&param);param.mode=SCE_NETCHECK_DIALOG_MODE_PSN;
    r=sceNetCheckDialogInit(&param);if(!r)active=1;REQUIRE(r==0,"psn_init",r);
    r=sceNetCheckDialogGetResult(NULL);REQUIRE((uint32_t)r==0x80020402u,"active_null_result",r);
    fill(&box,0xa5,sizeof(box));r=sceNetCheckDialogGetResult(&box.result);
    REQUIRE((uint32_t)r==0x80020410u&&unchanged(&box),"running_result_unchanged",r);
    r=sceNetCheckDialogTerm();REQUIRE((uint32_t)r==0x80020410u,"running_term",r);
    r=sceNetCheckDialogInit(&param);REQUIRE((uint32_t)r==0x80020401u,"busy_init",r);
    r=sceNetCheckDialogAbort();REQUIRE(r==0,"explicit_abort",r);
    r=sceNetCheckDialogGetStatus();REQUIRE(r==2,"aborted_finished",r);
    fill(&box,0xa5,sizeof(box));r=sceNetCheckDialogGetResult(&box.result);
    REQUIRE(r==0&&aborted(&box),"aborted_full_snapshot",r);
    fill(&box,0xa5,sizeof(box));r=sceNetCheckDialogGetResult(&box.result);
    REQUIRE(r==0&&aborted(&box),"aborted_snapshot_repeat",r);
    r=sceNetCheckDialogTerm();if(!r)active=0;REQUIRE(r==0,"abort_term",r);
    r=sceNetCheckDialogGetStatus();REQUIRE(r==0,"abort_term_none",r);
    sceNetCheckDialogParamInit(&param);param.mode=SCE_NETCHECK_DIALOG_MODE_PSN;
    r=sceNetCheckDialogInit(&param);if(!r)active=1;REQUIRE(r==0,"psn_reinit",r);
    r=sceNetCheckDialogGetStatus();REQUIRE(r==2,"psn_backend_finished",r);
    fill(&box,0xa5,sizeof(box));r=sceNetCheckDialogGetResult(&box.result);
    REQUIRE((uint32_t)r==0x80100c06u&&unchanged(&box),"psn_signout_unchanged",r);
    r=sceNetCheckDialogAbort();REQUIRE(r==0,"finished_abort",r);
    fill(&box,0xa5,sizeof(box));r=sceNetCheckDialogGetResult(&box.result);
    REQUIRE((uint32_t)r==0x80100c06u&&unchanged(&box),"finished_abort_preserves_failure",r);
    r=sceNetCheckDialogTerm();if(!r)active=0;REQUIRE(r==0,"psn_term",r);
    sceNetCheckDialogParamInit(&param);param.mode=SCE_NETCHECK_DIALOG_MODE_ADHOC_CONN;
    r=sceNetCheckDialogInit(&param);if(!r)active=1;REQUIRE(r==0,"adhoc_init",r);
    r=sceNetCheckDialogGetStatus();REQUIRE(r==2,"adhoc_finished",r);
    fill(&box,0xa5,sizeof(box));r=sceNetCheckDialogGetResult(&box.result);
    REQUIRE((uint32_t)r==0x80020405u&&unchanged(&box),"adhoc_unsupported_unchanged",r);
    r=sceNetCheckDialogTerm();if(!r)active=0;REQUIRE(r==0,"adhoc_term",r);
    r=sceNetCheckDialogGetStatus();REQUIRE(r==0,"final_none",r);
    r=sceNetCheckDialogTerm();REQUIRE((uint32_t)r==0x80020411u,"repeat_term",r);
cleanup:
    if(active){r=sceNetCheckDialogAbort();check(r==0,"cleanup_abort",r);r=sceNetCheckDialogTerm();check(r==0,"cleanup_term",r);if(!r)active=0;}
    if(!failed&&!io_failed&&!active){check(1,"cleanup",0);check(1,"complete",passes+1);}
    int status=failed||io_failed||active?1:0;sceKernelExitProcess(status);return status;
}
