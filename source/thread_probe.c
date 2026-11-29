#include <stdio.h>
#include <stdatomic.h>
#include <inttypes.h>
#include <switch.h>
#include "config.h"
#include "thread_probe.h"
#include "media_probe.h"
#ifndef THREAD_PROBE_FLAG
#define THREAD_PROBE_FLAG VITA2HOS_ROOT_PATH "/thread-probe.enabled"
#endif
#ifndef THREAD_PROBE_DELAY_NS
#define THREAD_PROBE_DELAY_NS UINT64_C(1500000000)
#endif
static Thread probe_thread;
static bool running;
static atomic_bool active,stopping;
static atomic_uint focused_uid;
static ThreadProbeSample sample_thread;
static void (*exit_title)(void);
static bool delay_until(uint64_t start,uint64_t delay)
{
    while(armTicksToNs(armGetSystemTick()-start)<delay) {
        if(atomic_load_explicit(&stopping,memory_order_acquire))return false;
        svcSleepThread(50000000);
    }
    return !atomic_load_explicit(&stopping,memory_order_acquire);
}
static void probe_main(void *unused)
{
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
    atomic_store(&focused_uid,0);atomic_store(&stopping,false);
    if(R_FAILED(threadCreate(&probe_thread,probe_main,NULL,NULL,0x10000,0x1c,-2)))return -1;
    if(R_FAILED(threadStart(&probe_thread))) {threadClose(&probe_thread);return -1;}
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
