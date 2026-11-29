#define _POSIX_C_SOURCE 200809L
#define TEST_THREADED_MUTEX
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
static char flag_path[512],report_path[512];
#define MEDIA_PROBE_FLAG flag_path
#define MEDIA_PROBE_REPORT report_path
#include "../../source/media_probe.c"
#include "../../source/modules/SceSysmodule.c"
#include "../../source/modules/SceMp4.c"
#include "../../source/missing_imports.c"
#include "../../source/module.c"
bool SceNet_host_ready(void){return false;}
bool SceNet_is_initialized(void){return false;}
bool SceNpTrophy_is_initialized(void){return false;}
bool SceAppUtil_is_initialized(void){return false;}
void log_printf(const char *format,...){(void)format;}
SceUID sceIoOpen(const char *p,int f,SceMode m){(void)p;(void)f;(void)m;assert(0);return -1;}
int sceIoClose(SceUID fd){(void)fd;assert(0);return -1;}
int sceIoPread(SceUID fd,void *p,SceSize n,SceOff o){(void)fd;(void)p;(void)n;(void)o;assert(0);return -1;}
int sceIoGetstatByFd(SceUID fd,SceIoStat *p){(void)fd;(void)p;assert(0);return -1;}
uintptr_t missing_import_stub_address(unsigned index){return UINT32_C(0x70000000)+index*4;}
static size_t read_report(char *out,size_t capacity)
{
    FILE *file=fopen(report_path,"rb");assert(file);
    size_t n=fread(out,1,capacity-1,file);assert(!ferror(file));assert(!fclose(file));out[n]=0;return n;
}
static void *writer(void *opaque)
{
    unsigned id=(unsigned)(uintptr_t)opaque;
    for(unsigned i=0;i<300;i++)media_probe_record("ROW thread=%u value=%u",id,i);
    return NULL;
}
static pthread_barrier_t focus_gate;
static atomic_uint callback_count;
static void focus_callback_mock(void)
{
    assert(mutexTryLock(&media_probe_lock));mutexUnlock(&media_probe_lock);
    atomic_fetch_add(&callback_count,1);
}
static void *focus_worker(void *unused)
{
    (void)unused;assert(!media_probe_claim_kernel_event());assert(!media_probe_claim_delay_event());
    media_probe_focus_current_thread();assert(media_probe_claim_kernel_event());
    assert(media_probe_claim_delay_event());
    (void)pthread_barrier_wait(&focus_gate);
    (void)pthread_barrier_wait(&focus_gate);
    assert(!media_probe_claim_kernel_event()); /* another thread finished this lifecycle */
    assert(!media_probe_claim_delay_event());
    return NULL;
}
static void focus_tests(void)
{
    media_probe_set_focus_callback(focus_callback_mock);
    assert(!media_probe_claim_kernel_event());media_probe_focus_current_thread();
    for(unsigned i=0;i<4;++i)assert(media_probe_claim_delay_event());
    assert(!media_probe_claim_delay_event());
    for(unsigned i=0;i<32;++i)assert(media_probe_claim_kernel_event());
    assert(!media_probe_claim_kernel_event());media_probe_focus_current_thread();
    assert(!media_probe_claim_kernel_event()); /* repeated queries do not reset the budget */
    assert(!media_probe_claim_delay_event());
    assert(atomic_load(&callback_count)==1);
    assert(!pthread_barrier_init(&focus_gate,NULL,2));pthread_t thread;
    assert(!pthread_create(&thread,NULL,focus_worker,NULL));
    (void)pthread_barrier_wait(&focus_gate);media_probe_finish();
    assert(!media_probe_claim_kernel_event());(void)pthread_barrier_wait(&focus_gate);
    assert(!media_probe_claim_delay_event());
    assert(!pthread_join(thread,NULL) && !pthread_barrier_destroy(&focus_gate));
    media_probe_focus_current_thread();assert(media_probe_claim_kernel_event());
    assert(media_probe_claim_delay_event());
    assert(atomic_load(&callback_count)==3);media_probe_set_focus_callback(NULL);
}
static void normal_module_cycle(void)
{
    assert(sceSysmoduleIsLoaded(SCE_SYSMODULE_MP4)==(int)SCE_SYSMODULE_ERROR_UNLOADED);
    assert(!sceSysmoduleLoadModule(SCE_SYSMODULE_MP4));
    assert(!sceSysmoduleLoadModule(SCE_SYSMODULE_MP4));
    assert(!sceSysmoduleIsLoaded(SCE_SYSMODULE_MP4));
    const uint32_t nids[]={0xcb91cebc,0xd2871f1c,0xc05dff01,0x05474af0,0x920623c8,
        0x30e49e4d,0xd5b26179,0x8be0e3d3,0x609e57ad,0x40351e1a,0x96676ba0,
        0x32a15788,0x40c64dc0,0x20a01112,0xd092a066,0x7b4832fe,0x94e1305d,
        0xefe299c9,0xa870587f,0xa7c09746,0x6b69f900};
    for(unsigned i=0;i<sizeof(nids)/sizeof(nids[0]);++i)
        assert(module_get_func_export(0x8feacabd,nids[i]));
    assert(!sceSysmoduleUnloadModule(SCE_SYSMODULE_MP4));
    assert(sceSysmoduleIsLoaded(SCE_SYSMODULE_MP4)==(int)SCE_SYSMODULE_ERROR_UNLOADED);
    assert(sceSysmoduleUnloadModule(SCE_SYSMODULE_MP4)==(int)SCE_SYSMODULE_ERROR_UNLOADED);
    assert(!sceSysmoduleLoadModule(SCE_SYSMODULE_MP4));SceSysmodule_finish();
    assert(sceSysmoduleIsLoaded(SCE_SYSMODULE_MP4)==(int)SCE_SYSMODULE_ERROR_UNLOADED);
}
int main(void)
{
    char dir[]="/tmp/codex-media-probe-XXXXXX";assert(mkdtemp(dir));
    assert(snprintf(flag_path,sizeof(flag_path),"%s/enabled",dir)>0);
    assert(snprintf(report_path,sizeof(report_path),"%s/report.txt",dir)>0);
    assert(!media_probe_active());
    media_probe_focus_current_thread();assert(!media_probe_claim_kernel_event());assert(!media_probe_claim_delay_event());
    normal_module_cycle();
    media_probe_record("disabled");assert(access(report_path,F_OK));
    FILE *flag=fopen(flag_path,"wb");assert(flag && !fclose(flag));
    assert(!media_probe_active()); /* sampled once per lifecycle */
    SceSysmodule_finish();assert(media_probe_active());
    focus_tests();
    assert(!sceSysmoduleLoadModule(SCE_SYSMODULE_MP4));
    assert(!sceSysmoduleIsLoaded(SCE_SYSMODULE_MP4));
    assert(!sceSysmoduleUnloadModule(SCE_SYSMODULE_MP4));
    assert(sceSysmoduleIsLoaded(SCE_SYSMODULE_MP4)==(int)SCE_SYSMODULE_ERROR_UNLOADED);
    __typeof__(&sceMp4OpenFile) open_export=
        module_get_func_export(0x8feacabd,0x05474af0);
    assert(open_export==(void *)sceMp4OpenFile);
    struct {uint32_t before;Mp4Allocator value;uint32_t after;} guard={0x13579bdf,{NULL,NULL,NULL},0xa5a55a5a},before_guard;
    memcpy(&before_guard,&guard,sizeof(guard));
    assert(open_export("owned",NULL,&guard.value,0,0,0,0)==0);
    assert(!memcmp(&guard,&before_guard,sizeof(guard)));
    assert(open_export(NULL,(void *)1,(void *)2,3,4,5,6)==0);
    unsigned owner=0;
    assert(missing_import_bind(&owner,0x8feacabd,0x05474af0,0x8177bad0)==missing_import_stub_address(0));
    assert(missing_import_report(0,0x8153470f,0x11,0x22,0x33,0x44)==(int)SCE_KERNEL_ERROR_MODULEMGR_NO_FUNC_NID);
    unsigned before=records;
    assert(missing_import_report(0,0x8153470f,0x11,0x22,0x33,0x44)==(int)SCE_KERNEL_ERROR_MODULEMGR_NO_FUNC_NID);
    assert(records==before); /* first-use only, not one record per invocation */
    char output[65536];read_report(output,sizeof(output));
    assert(strstr(output,"SYSMODULE_LOAD id=0x002d result=0x00000000"));
    assert(strstr(output,"implementation=hle callback_io=1"));
    assert(strstr(output,"MP4_OPEN_RESULT result=0x00000000"));
    assert(strstr(output,"library=0x8feacabd nid=0x05474af0 stub=0x8177bad0"));
    assert(strstr(output,"return_address=0x8153470f r0=0x00000011 r1=0x00000022 r2=0x00000033 r3=0x00000044"));
    assert(strstr(output,"result=0x8002d00b"));
    missing_import_release(&owner);assert(!unlink(report_path));media_probe_finish();
    pthread_t threads[4];for(unsigned i=0;i<4;i++)assert(!pthread_create(&threads[i],NULL,writer,(void*)(uintptr_t)i));
    for(unsigned i=0;i<4;i++)assert(!pthread_join(threads[i],NULL));
    size_t n=read_report(output,sizeof(output));unsigned lines=0;
    for(size_t i=0;i<n;i++)if(output[i]=='\n')lines++;
    assert(lines==MEDIA_PROBE_LIMIT && records==MEDIA_PROBE_LIMIT);
    assert(!unlink(report_path));media_probe_finish();assert(!mkdir(report_path,0700));
    assert(!sceSysmoduleLoadModule(SCE_SYSMODULE_MP4)); /* report IO fails; result unchanged */
    assert(!sceSysmoduleIsLoaded(SCE_SYSMODULE_MP4));
    assert(!rmdir(report_path));assert(!unlink(flag_path));SceSysmodule_finish();
    assert(!media_probe_active());normal_module_cycle();assert(access(report_path,F_OK));
    assert(!rmdir(dir));
    puts("Media probe: normal MP4 availability/all21 exports, opt-in logging, unsupported error/arguments, bounded concurrent records, IO failure and lifecycle reset passed.");
}
