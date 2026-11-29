#include <stdbool.h>
#include <stdarg.h>
#include <stdatomic.h>
static _Thread_local bool focused;
static bool trace_claim(void);
static void trace_record(const char *,...);
#define LW_TRACE_CLAIM trace_claim
#define LW_TRACE_RECORD trace_record
#define main baseline_main
#include "lwmutex.c"
#undef main
static atomic_bool entered,allow_log;
static atomic_uint trace_count;
static char rows[32][512];
static bool delete_during_error;
static SceKernelLwMutexWork *trace_work;
static bool trace_claim(void) {return focused;}
static void trace_record(const char *format,...)
{
    /* A real diagnostic writer is allowed to block or query other services. */
    assert(mutexTryLock(&lw_lock));mutexUnlock(&lw_lock);
    unsigned index=atomic_fetch_add(&trace_count,1);assert(index<32);
    va_list arguments;va_start(arguments,format);
    int length=vsnprintf(rows[index],sizeof(rows[index]),format,arguments);va_end(arguments);
    assert(length>0 && (unsigned)length<sizeof(rows[index]));
    if(strstr(rows[index],"KERNEL_MUTEX_WAIT")) {
        atomic_store(&entered,true);
        while(!atomic_load(&allow_log))sched_yield();
    }
    if(delete_during_error && strstr(rows[index],"KERNEL_MUTEX_ERROR")) {
        delete_during_error=false;
        assert(!sceKernelDeleteLwMutex(trace_work));
        assert(!sceKernelCreateLwMutex(trace_work,"replacement",0,0,NULL));
    }
}
static void *focused_worker(void *argument) {focused=true;return worker(argument);}
static void await_log(void)
{
    uint64_t start=armGetSystemTick();
    while(!atomic_load(&entered)) {
        assert(armTicksToNs(armGetSystemTick()-start)<1000000000);sched_yield();
    }
}
int main(void)
{
    assert(!baseline_main() && !atomic_load(&trace_count));
    mutexInit(&lw_lock);current_thread.uid=1000;current_thread.priority=160;
    for(unsigned deleted=0;deleted<2;++deleted) {
        SceKernelLwMutexWork work;assert(!sceKernelCreateLwMutex(&work,"traced",0,1,NULL));
        Worker waiting={.work=&work,.priority=160,.count=1,.timeout=1000000};
        atomic_store(&entered,false);atomic_store(&allow_log,false);unsigned begin=atomic_load(&trace_count);
        pthread_t thread;assert(!pthread_create(&thread,NULL,focused_worker,&waiting));await_log();
        wait_pending(&work,1);
        SceUID replacement=0;
        if(deleted) {
            assert(!sceKernelDeleteLwMutex(&work));
            assert(!sceKernelCreateLwMutex(&work,"replacement",0,0,NULL));replacement=mirror(&work).uid;
        } else assert(!sceKernelUnlockLwMutex(&work,1));
        atomic_store(&allow_log,true);assert(!pthread_join(thread,NULL));
        assert(deleted?(uint32_t)waiting.result==SCE_KERNEL_ERROR_WAIT_DELETE:waiting.result==0);
        assert(atomic_load(&trace_count)==begin+2 && strstr(rows[begin],"result=pending") && strstr(rows[begin+1],"KERNEL_MUTEX_WAKE"));
        if(deleted)assert(mirror(&work).uid==replacement && !mirror(&work).count);
        assert(!sceKernelDeleteLwMutex(&work));
    }
    SceKernelLwMutexWork work;assert(!sceKernelCreateLwMutex(&work,"error",0,1,NULL));
    focused=true;trace_work=&work;delete_during_error=true;SceUID old=mirror(&work).uid;
    assert((uint32_t)sceKernelTryLockLwMutex(&work,1)==SCE_KERNEL_ERROR_LW_MUTEX_RECURSIVE);
    assert(mirror(&work).uid!=old && !mirror(&work).count && !delete_during_error);
    assert(!sceKernelDeleteLwMutex(&work));focused=false;
    assert(!lw_mutexes && !pthread_mutex_destroy(&lw_lock));
    puts("Mutex diagnostics: baseline unchanged, unlocked logger, handoff before log returns, delete/recreate during wait/error and original results passed.");
}
