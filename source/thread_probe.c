#include <stdio.h>
#include <stdatomic.h>
#include <inttypes.h>
#include <errno.h>
#include <switch.h>
#include "config.h"
#include "thread_probe.h"
#include "media_probe.h"
#include "thread_probe_request.h"
#ifndef THREAD_PROBE_FLAG
#define THREAD_PROBE_FLAG VITA2HOS_ROOT_PATH "/thread-probe.enabled"
#endif
#ifndef THREAD_PROBE_DELAY_NS
#define THREAD_PROBE_DELAY_NS UINT64_C(1500000000)
#endif
#ifndef THREAD_PROBE_REQUEST_FLAG
#define THREAD_PROBE_REQUEST_FLAG VITA2HOS_ROOT_PATH "/thread-probe.requests.enabled"
#endif
#ifndef THREAD_PROBE_REQUEST_PATH
#define THREAD_PROBE_REQUEST_PATH VITA2HOS_ROOT_PATH "/thread-probe.request"
#endif
#ifndef THREAD_PROBE_STATUS_PATH
#define THREAD_PROBE_STATUS_PATH VITA2HOS_ROOT_PATH "/thread-probe.status.json"
#endif
#ifndef THREAD_PROBE_STATUS_TEMP_PATH
#define THREAD_PROBE_STATUS_TEMP_PATH VITA2HOS_ROOT_PATH "/thread-probe.status.json.tmp"
#endif
#ifndef THREAD_PROBE_REPORT_PATH
#define THREAD_PROBE_REPORT_PATH VITA2HOS_ROOT_PATH "/thread-probe.txt"
#endif
#ifndef THREAD_PROBE_REQUEST_LIFETIME_NS
#define THREAD_PROBE_REQUEST_LIFETIME_NS UINT64_C(600000000000)
#endif
#ifndef THREAD_PROBE_REQUEST_POLL_NS
#define THREAD_PROBE_REQUEST_POLL_NS UINT64_C(250000000)
#endif
#ifndef THREAD_PROBE_SAMPLE_INTERVAL_NS
#define THREAD_PROBE_SAMPLE_INTERVAL_NS UINT64_C(500000000)
#endif
static Thread probe_thread;
static bool running;
static bool request_mode;
static uint64_t request_epoch;
static atomic_bool active,stopping;
static atomic_uint focused_uid;
static ThreadProbeSample sample_thread;
static void (*exit_title)(void);
static bool request_status(const char *phase,uint64_t sequence,uint32_t uid,unsigned accepted,unsigned completed)
{
    FILE *file=fopen(THREAD_PROBE_STATUS_TEMP_PATH,"wb");
    if(!file)return false;
    int count=fprintf(file,"{\"protocol\":1,\"epoch\":\"%016" PRIx64 "\",\"phase\":\"%s\","
        "\"sequence\":\"%016" PRIx64 "\",\"uid\":%" PRIu32 ",\"accepted\":%u,\"completed\":%u,\"limit\":8}\n",
        request_epoch,phase,sequence,uid,accepted,completed);
    bool closed=fclose(file)==0;
    if(count<=0 || !closed)return false;
    if(!rename(THREAD_PROBE_STATUS_TEMP_PATH,THREAD_PROBE_STATUS_PATH))return true;
    /* Some SD devoptabs cannot replace an existing rename destination. A
     * reader may briefly see absence, but never a partially written JSON. */
    if(errno!=EEXIST && errno!=ENOTEMPTY)return false;
    return remove(THREAD_PROBE_STATUS_PATH)==0 && rename(THREAD_PROBE_STATUS_TEMP_PATH,THREAD_PROBE_STATUS_PATH)==0;
}
static bool request_report(uint64_t sequence,uint32_t uid,unsigned index,int found,const NativeThreadSample *sample)
{
    /* The capture function has resumed the target and released its registry
     * lock. No file or logger operation occurs while the target is paused. */
    FILE *file=fopen(THREAD_PROBE_REPORT_PATH,"ab");if(!file)return false;
    int count=fprintf(file,"THREAD_CONTEXT_SAMPLE epoch=%016" PRIx64 " sequence=%016" PRIx64
        " uid=0x%08" PRIx32 " index=%u lookup=%d pause=0x%08" PRIx32
        " read=0x%08" PRIx32 " resume=0x%08" PRIx32 " paused=%u resumed=%u guards=%u isa32=%u"
        " pc=0x%016" PRIx64 " sp=0x%016" PRIx64 " lr=0x%016" PRIx64 " fp=0x%016" PRIx64 " psr=0x%08" PRIx32 "\n",
        request_epoch,sequence,uid,index,found,sample->pause_result,sample->read_result,sample->resume_result,
        (unsigned)sample->paused,(unsigned)sample->resumed,(unsigned)sample->guards_ok,(unsigned)sample->arm32,
        sample->pc,sample->sp,sample->lr,sample->fp,sample->pstate);
    bool closed=fclose(file)==0;return count>0 && closed;
}
static bool delay_until(uint64_t start,uint64_t delay)
{
    while(armTicksToNs(armGetSystemTick()-start)<delay) {
        if(atomic_load_explicit(&stopping,memory_order_acquire))return false;
        svcSleepThread(50000000);
    }
    return !atomic_load_explicit(&stopping,memory_order_acquire);
}
static void request_main(void)
{
    uint64_t start=armGetSystemTick(),previous=0;unsigned accepted=0,completed=0;uint32_t uid=0;
    if(!request_status("ready",0,0,0,0))return;
    while(!atomic_load_explicit(&stopping,memory_order_acquire) && accepted<8 &&
          armTicksToNs(armGetSystemTick()-start)<THREAD_PROBE_REQUEST_LIFETIME_NS) {
        unsigned char bytes[THREAD_PROBE_REQUEST_SIZE+1];size_t size=0;
        FILE *file=fopen(THREAD_PROBE_REQUEST_PATH,"rb");
        if(file) {size=fread(bytes,1,sizeof(bytes),file);bool okay=!ferror(file);if(fclose(file) || !okay)size=0;}
        ThreadProbeRequest request;
        if(thread_probe_request_decode(bytes,size,request_epoch,previous,&request)) {
            previous=request.sequence;uid=request.uid;++accepted;completed=0;
            if(!request_status("sampling",previous,uid,accepted,completed))return;
            for(unsigned i=0;i<3 && !atomic_load_explicit(&stopping,memory_order_acquire);++i) {
                NativeThreadSample sample={0};int found=sample_thread(uid,&sample);
                if(sample.fatal) {exit_title();return;}
                if(!request_report(previous,uid,i,found,&sample)) {
                    (void)request_status("report_error",previous,uid,accepted,completed);return;
                }
                ++completed;
                if(i<2 && !delay_until(armGetSystemTick(),THREAD_PROBE_SAMPLE_INTERVAL_NS))break;
            }
            if(!request_status(completed==3?"completed":"cancelled",previous,uid,accepted,completed))return;
        }
        if(!delay_until(armGetSystemTick(),THREAD_PROBE_REQUEST_POLL_NS))break;
    }
    (void)request_status(accepted==8?"limit":"stopped",previous,uid,accepted,completed);
}
static void probe_main(void *unused)
{
    if(request_mode) {request_main();return;}
    (void)unused;uint32_t uid=0;
    while(!atomic_load_explicit(&stopping,memory_order_acquire)) {
        uid=atomic_load_explicit(&focused_uid,memory_order_acquire);
        if(uid)break;
        svcSleepThread(50000000);
    }
    if(!uid || !delay_until(armGetSystemTick(),THREAD_PROBE_DELAY_NS))return;
    for(unsigned i=0;i<3;++i) {
        NativeThreadSample sample={0};int found=sample_thread(uid,&sample);
        /* A failed resume must not acquire a logger/file lock potentially held
         * by the paused target. Whole-process exit retains all mappings. */
        if(sample.fatal) {exit_title();return;}
        media_probe_record("THREAD_CONTEXT_SAMPLE uid=0x%08" PRIx32 " index=%u lookup=%d pause=0x%08" PRIx32
            " read=0x%08" PRIx32 " resume=0x%08" PRIx32 " paused=%u resumed=%u guards=%u isa32=%u"
            " pc=0x%016" PRIx64 " sp=0x%016" PRIx64 " lr=0x%016" PRIx64 " fp=0x%016" PRIx64 " psr=0x%08" PRIx32,
            uid,i,found,sample.pause_result,sample.read_result,sample.resume_result,(unsigned)sample.paused,
            (unsigned)sample.resumed,(unsigned)sample.guards_ok,(unsigned)sample.arm32,sample.pc,sample.sp,sample.lr,sample.fp,sample.pstate);
        if(i<2 && !delay_until(armGetSystemTick(),UINT64_C(500000000)))return;
    }
}
void thread_probe_focus(uint32_t uid)
{
    if(!uid || !atomic_load_explicit(&active,memory_order_acquire))return;
    unsigned expected=0;
    (void)atomic_compare_exchange_strong_explicit(&focused_uid,&expected,uid,memory_order_release,memory_order_relaxed);
}
int thread_probe_start(ThreadProbeSample sample,void (*fatal_exit)(void))
{
    if(running)return atomic_load_explicit(&stopping,memory_order_acquire)?-1:1;
    FILE *flag=fopen(THREAD_PROBE_FLAG,"rb");if(!flag)return 0;fclose(flag);
    if(!media_probe_active())return 0;
    if(!sample || !fatal_exit)return -1;
#ifdef __SWITCH__
    if(!envIsSyscallHinted(0x32) || !envIsSyscallHinted(0x33))return -1;
#endif
    sample_thread=sample;exit_title=fatal_exit;
    flag=fopen(THREAD_PROBE_REQUEST_FLAG,"rb");request_mode=flag!=NULL;if(flag)fclose(flag);
    if(request_mode) {
        request_epoch=armGetSystemTick();if(!request_epoch)request_epoch=1;
        FILE *report=fopen(THREAD_PROBE_REPORT_PATH,"wb");if(!report)return -1;
        int count=fprintf(report,"thread-probe-v2 epoch=%016" PRIx64 "\n",request_epoch);
        bool closed=fclose(report)==0;
        if(count<=0 || !closed || !request_status("starting",0,0,0,0))return -1;
    }
    atomic_store(&focused_uid,0);atomic_store(&stopping,false);
    if(R_FAILED(threadCreate(&probe_thread,probe_main,NULL,NULL,0x10000,0x1c,-2))) {
        if(request_mode)(void)request_status("start_error",0,0,0,0);
        return -1;
    }
    if(R_FAILED(threadStart(&probe_thread))) {
        threadClose(&probe_thread);if(request_mode)(void)request_status("start_error",0,0,0,0);return -1;
    }
    running=true;atomic_store_explicit(&active,true,memory_order_release);return 1;
}
int thread_probe_finish(void)
{
    atomic_store_explicit(&active,false,memory_order_release);
    if(!running)return 0;
    atomic_store_explicit(&stopping,true,memory_order_release);
    if(R_FAILED(waitSingle(waiterForThread(&probe_thread),UINT64_C(500000000))))return -1;
    threadClose(&probe_thread);running=false;return 0;
}
