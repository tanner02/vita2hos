#include <limits.h>
#include <inttypes.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include <psp2/kernel/error.h>
#include <psp2/kernel/threadmgr/lw_mutex.h>
#include <psp2/kernel/threadmgr/mutex.h>
#include <psp2/kernel/threadmgr/lw_cond.h>
#include <psp2/kernel/threadmgr/cond.h>

#include "module.h"
#include "modules/SceKernelThreadMgr.h"
#include "modules/SceSysmem.h"
#include "media_probe.h"
#include "process_sdk.h"
#ifndef LW_TRACE_CLAIM
#define LW_TRACE_CLAIM media_probe_claim_kernel_event
#define LW_TRACE_RECORD media_probe_record
#endif

/* Work-area offsets from the pinned Vita3K kernel types. Native synchronization
 * objects are kept separately; they do not share this layout or owner IDs. */
typedef struct {
    uint32_t owner, unknown;
    int32_t count;
    uint32_t attr;
    SceUID uid;
    uint32_t reserved[3];
} LwWorkLayout;
_Static_assert(sizeof(LwWorkLayout) == sizeof(SceKernelLwMutexWork), "LwMutex work ABI");

typedef struct LwWaiter {
    struct LwWaiter *next;
    CondVar condition;
    SceUID owner;
    int count, priority, result;
    bool done;
} LwWaiter;

typedef struct LwMutex {
    struct LwMutex *next;
    SceKernelLwMutexWork *work;
    SceUID uid, owner;
    unsigned int attr, references, handles;
    int count;
    LwWaiter *waiters;
    bool deleted, named;
    SceKernelLwMutexWork named_work;
    char name[32];
} LwMutex;

static Mutex lw_lock;
static LwMutex *lw_mutexes;
typedef struct MutexHandle {
    struct MutexHandle *next;
    LwMutex *mutex;
    SceUID uid;
    bool opened;
} MutexHandle;
static MutexHandle *mutex_handles;
typedef struct {
    SceUID uid,owner,thread;
    uintptr_t work,caller;
    unsigned attr;
    int held,requested;
    bool named;
} MutexTrace;
static MutexTrace snapshot_mutex(LwMutex *m,VitaThreadInfo *thread,int count,uintptr_t caller)
{
    return (MutexTrace){m->uid,m->owner,thread->uid,(uintptr_t)m->work,caller,m->attr,m->count,count,m->named};
}
/* Always called without lw_lock. The trace contains copied values only; the
 * work area can be deleted/reused while the diagnostic writer runs. */
static void emit_mutex_trace(const char *phase,const MutexTrace *trace,int result)
{
    char outcome[24];
    if(!strcmp(phase,"WAIT"))strcpy(outcome,"pending");
    else snprintf(outcome,sizeof(outcome),"0x%08" PRIx32,(uint32_t)result);
    LW_TRACE_RECORD("KERNEL_MUTEX_%s uid=0x%08" PRIx32 " work=0x%08" PRIxPTR
        " thread=0x%08" PRIx32 " owner=0x%08" PRIx32 " held=%d requested=%d attr=0x%08x named=%u caller=0x%08" PRIxPTR " result=%s",
        phase,(uint32_t)trace->uid,trace->work,(uint32_t)trace->thread,(uint32_t)trace->owner,
        trace->held,trace->requested,trace->attr,(unsigned)trace->named,trace->caller,outcome);
}
static int trace_mutex_error_locked(LwMutex *m,VitaThreadInfo *thread,int count,uintptr_t caller,int result)
{
    if(!LW_TRACE_CLAIM())return result;
    MutexTrace trace=snapshot_mutex(m,thread,count,caller);
    ++m->references;
    mutexUnlock(&lw_lock);emit_mutex_trace("ERROR",&trace,result);mutexLock(&lw_lock);
    if(--m->references==0)free(m);
    return result;
}

static int validate_work(SceKernelLwMutexWork *work)
{
    if (!work) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    if ((uintptr_t)work % _Alignof(SceKernelLwMutexWork))
        return SCE_KERNEL_ERROR_ILLEGAL_ALIGNMENT;
    return 0;
}

static LwMutex *find_mutex_work(SceKernelLwMutexWork *work)
{
    for (LwMutex *m = lw_mutexes; m; m = m->next)
        if (m->work == work) return m;
    return NULL;
}

static LwMutex *find_lwmutex(SceKernelLwMutexWork *work)
{
    LwMutex *m=find_mutex_work(work);
    return m && !m->named ? m : NULL;
}

static void publish_lwmutex(LwMutex *m, bool deleted)
{
    const uint32_t owner = deleted ? 0 : m->owner;
    const int32_t count = deleted ? 0 : m->count;
    const SceUID uid = deleted ? -1 : m->uid;
    memcpy((char *)m->work + offsetof(LwWorkLayout, owner), &owner, sizeof(owner));
    memcpy((char *)m->work + offsetof(LwWorkLayout, count), &count, sizeof(count));
    memcpy((char *)m->work + offsetof(LwWorkLayout, attr), &m->attr, sizeof(m->attr));
    memcpy((char *)m->work + offsetof(LwWorkLayout, uid), &uid, sizeof(uid));
}

static void handoff_lwmutex(LwMutex *m)
{
    if (m->count) return;
    m->owner = 0;
    for (LwWaiter *w = m->waiters; w; w = w->next) {
        if (w->done) continue;
        m->owner = w->owner;
        m->count = w->count;
        w->result = 0;
        w->done = true;
        condvarWakeAll(&w->condition);
        break;
    }
}

EXPORT(SceLibKernel, 0xDA6EC8EF, int, sceKernelCreateLwMutex, SceKernelLwMutexWork *work,
       const char *name, unsigned int attr, int count, const SceKernelLwMutexOptParam *option)
{
    int result = validate_work(work);
    if (result) return result;
    if (!name) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    if (attr & ~(SCE_KERNEL_MUTEX_ATTR_RECURSIVE | SCE_KERNEL_ATTR_THREAD_PRIO))
        return SCE_KERNEL_ERROR_ILLEGAL_ATTR;
    if (count < 0 || (!(attr & SCE_KERNEL_MUTEX_ATTR_RECURSIVE) && count > 1))
        return SCE_KERNEL_ERROR_ILLEGAL_COUNT;
    if (option && option->size != sizeof(*option))
        return SCE_KERNEL_ERROR_INVALID_ARGUMENT_SIZE;
    VitaThreadInfo *thread = SceKernelThreadMgr_get_thread_info();
    if (count && (!thread || thread->uid <= 0)) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    LwMutex *m = calloc(1, sizeof(*m));
    if (!m) return SCE_KERNEL_ERROR_NO_MEMORY;
    m->work = work;
    m->uid = SceSysmem_get_next_uid();
    m->owner = count ? thread->uid : 0;
    m->attr = attr;
    m->count = count;
    m->references = 1;
    mutexLock(&lw_lock);
    if (find_mutex_work(work)) {
        mutexUnlock(&lw_lock);
        free(m);
        return SCE_KERNEL_ERROR_INVALID_ARGUMENT;
    }
    memset(work, 0, sizeof(*work));
    publish_lwmutex(m, false);
    m->next = lw_mutexes;
    lw_mutexes = m;
    mutexUnlock(&lw_lock);
    return 0;
}

/* Caller holds lw_lock and owns a reference until this function can enqueue
 * its own waiter. The condition path uses the original object, never a reused
 * work-area address. The deadline covers both condition and mutex phases. */
static int acquire_lwmutex_locked(LwMutex *m, VitaThreadInfo *thread, int count,
                                  bool only_try, uint64_t start, uint64_t duration,
                                  bool timed,uintptr_t caller)
{
    if (m->deleted) return trace_mutex_error_locked(m,thread,count,caller,SCE_KERNEL_ERROR_WAIT_DELETE);
    if (!(m->attr & SCE_KERNEL_MUTEX_ATTR_RECURSIVE) && count != 1)
        return trace_mutex_error_locked(m,thread,count,caller,SCE_KERNEL_ERROR_ILLEGAL_COUNT);
    if (!m->count || m->owner == thread->uid) {
        if (m->count && !(m->attr & SCE_KERNEL_MUTEX_ATTR_RECURSIVE))
            return trace_mutex_error_locked(m,thread,count,caller,SCE_KERNEL_ERROR_LW_MUTEX_RECURSIVE);
        if (count > INT_MAX - m->count) return trace_mutex_error_locked(m,thread,count,caller,SCE_KERNEL_ERROR_LW_MUTEX_LOCK_OVF);
        m->owner = thread->uid;
        m->count += count;
        publish_lwmutex(m, false);
        return 0;
    }
    if (only_try) return SCE_KERNEL_ERROR_LW_MUTEX_FAILED_TO_OWN;
    LwWaiter waiter = {.owner = thread->uid, .count = count, .priority = thread->priority};
    condvarInit(&waiter.condition);
    ++m->references;
    LwWaiter **tail = &m->waiters;
    while (*tail && ((*tail)->done || !(m->attr & SCE_KERNEL_ATTR_THREAD_PRIO) ||
                     (*tail)->priority <= waiter.priority)) tail = &(*tail)->next;
    waiter.next = *tail;
    *tail = &waiter;
    bool traced=LW_TRACE_CLAIM();MutexTrace trace={0};
    if(traced) {
        trace=snapshot_mutex(m,thread,count,caller);
        /* Queue membership and the waiter reference pin this exact object
         * across logging, handoff, deletion and work-address replacement. */
        mutexUnlock(&lw_lock);emit_mutex_trace("WAIT",&trace,0);mutexLock(&lw_lock);
    }
    while (!waiter.done) {
        uint64_t elapsed = armTicksToNs(armGetSystemTick() - start);
        if (timed && elapsed >= duration) {
            waiter.result = SCE_KERNEL_ERROR_WAIT_TIMEOUT;
            break;
        }
        Result res = condvarWaitTimeout(&waiter.condition, &lw_lock,
                                       timed ? duration - elapsed : UINT64_MAX);
        if (R_FAILED(res) && res != 0xEA01 && !waiter.done) {
            waiter.result = SCE_KERNEL_ERROR_LW_MUTEX_ERROR;
            break;
        }
    }
    LwWaiter **link = &m->waiters;
    while (*link != &waiter) link = &(*link)->next;
    *link = waiter.next;
    int result = waiter.result;
    if (m->deleted) result = SCE_KERNEL_ERROR_WAIT_DELETE;
    if (--m->references == 0) free(m);
    if(traced) {mutexUnlock(&lw_lock);emit_mutex_trace("WAKE",&trace,result);mutexLock(&lw_lock);}
    return result;
}

static int lock_lwmutex(SceKernelLwMutexWork *work, int count, unsigned int *timeout,
                        bool only_try,uintptr_t caller)
{
    int result = validate_work(work);
    if (result) return result;
    if (count <= 0) return SCE_KERNEL_ERROR_ILLEGAL_COUNT;
    VitaThreadInfo *thread = SceKernelThreadMgr_get_thread_info();
    if (!thread || thread->uid <= 0) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    const uint64_t start = armGetSystemTick();
    const uint64_t duration = timeout ? (uint64_t)*timeout * 1000 : UINT64_MAX;
    mutexLock(&lw_lock);
    LwMutex *m = find_lwmutex(work);
    if (m) result=acquire_lwmutex_locked(m,thread,count,only_try,start,duration,timeout != NULL,caller);
    else result=SCE_KERNEL_ERROR_UNKNOWN_LW_MUTEX_ID;
    if (timeout) {
        uint64_t elapsed = armTicksToNs(armGetSystemTick() - start);
        *timeout = elapsed >= duration ? 0 : (unsigned int)((duration - elapsed) / 1000);
    }
    mutexUnlock(&lw_lock);
    return result;
}

EXPORT(SceLibKernel, 0x46E7BE7B, int, sceKernelLockLwMutex, SceKernelLwMutexWork *work,
       int count, unsigned int *timeout)
{
    return lock_lwmutex(work, count, timeout, false,(uintptr_t)__builtin_return_address(0));
}

EXPORT(SceLibKernel, 0xA6A2C915, int, sceKernelTryLockLwMutex, SceKernelLwMutexWork *work,
       int count)
{
    return lock_lwmutex(work, count, NULL, true,(uintptr_t)__builtin_return_address(0));
}

static int unlock_mutex_record_locked(LwMutex *m,VitaThreadInfo *thread,int count)
{
    if (!m->count || m->owner!=thread->uid) return SCE_KERNEL_ERROR_LW_MUTEX_NOT_OWNED;
    if (count>m->count) return SCE_KERNEL_ERROR_LW_MUTEX_UNLOCK_UDF;
    m->count-=count;
    handoff_lwmutex(m);
    publish_lwmutex(m,false);
    return 0;
}

EXPORT(SceLibKernel, 0x91FA6614, int, sceKernelUnlockLwMutex, SceKernelLwMutexWork *work,
       int count)
{
    int result = validate_work(work);
    if (result) return result;
    if (count <= 0) return SCE_KERNEL_ERROR_ILLEGAL_COUNT;
    VitaThreadInfo *thread = SceKernelThreadMgr_get_thread_info();
    if (!thread || thread->uid <= 0) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    mutexLock(&lw_lock);
    LwMutex *m = find_lwmutex(work);
    if (!m) result = SCE_KERNEL_ERROR_UNKNOWN_LW_MUTEX_ID;
    else result=unlock_mutex_record_locked(m,thread,count);
    mutexUnlock(&lw_lock);
    return result;
}

EXPORT(SceLibKernel, 0x120AFC8C, int, sceKernelUnlockLwMutex2, SceKernelLwMutexWork *work,
       int count)
{
    return sceKernelUnlockLwMutex(work, count);
}

static void delete_lwmutex_conditions(LwMutex *m);

static void delete_mutex_record_locked(LwMutex **link)
{
    LwMutex *m=*link;
    *link=m->next;m->deleted=true;
    publish_lwmutex(m,true);
    delete_lwmutex_conditions(m);
    for (LwWaiter *w=m->waiters;w;w=w->next) {
        if (w->done) continue;
        w->result=SCE_KERNEL_ERROR_WAIT_DELETE;w->done=true;
        condvarWakeAll(&w->condition);
    }
    if (--m->references==0) free(m);
}

EXPORT(SceLibKernel, 0x244E76D2, int, sceKernelDeleteLwMutex, SceKernelLwMutexWork *work)
{
    int result = validate_work(work);
    if (result) return result;
    mutexLock(&lw_lock);
    LwMutex **link = &lw_mutexes;
    while (*link && ((*link)->named || (*link)->work != work)) link = &(*link)->next;
    LwMutex *m = *link;
    const bool found = m != NULL;
    if (m) delete_mutex_record_locked(link);
    mutexUnlock(&lw_lock);
    return found ? 0 : SCE_KERNEL_ERROR_UNKNOWN_LW_MUTEX_ID;
}

static LwMutex *find_named_mutex(SceUID uid)
{
    for (MutexHandle *h=mutex_handles;h;h=h->next) if (h->uid==uid) return h->mutex;
    return NULL;
}
static int named_mutex_result(int result)
{
    /* Named and lightweight mutex error groups use corresponding offsets. */
    if ((uint32_t)result>=SCE_KERNEL_ERROR_LW_MUTEX_ERROR &&
        (uint32_t)result<=SCE_KERNEL_ERROR_LW_MUTEX_NOT_OWNED)
        return (int)((uint32_t)result-0x40u);
    return result;
}
EXPORT(SceLibKernel,0xED53334A,SceUID,sceKernelCreateMutex,const char *name,SceUInt attr,
       int count,SceKernelMutexOptParam *option)
{
    if (!name) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    if (attr & ~(SCE_KERNEL_MUTEX_ATTR_RECURSIVE|SCE_KERNEL_ATTR_THREAD_PRIO|SCE_KERNEL_ATTR_OPENABLE))
        return SCE_KERNEL_ERROR_ILLEGAL_ATTR;
    if ((attr&SCE_KERNEL_ATTR_OPENABLE) && strnlen(name,32)==32)
        return SCE_KERNEL_ERROR_UID_NAME_TOO_LONG;
    if (count<0 || (!(attr&SCE_KERNEL_MUTEX_ATTR_RECURSIVE) && count>1))
        return SCE_KERNEL_ERROR_ILLEGAL_COUNT;
    if (option && option->size!=sizeof(*option)) return SCE_KERNEL_ERROR_INVALID_ARGUMENT_SIZE;
    if (option && option->ceilingPriority) return SCE_KERNEL_ERROR_INVALID_ARGUMENT;
    VitaThreadInfo *thread=SceKernelThreadMgr_get_thread_info();
    if (count && (!thread || thread->uid<=0)) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    LwMutex *m=calloc(1,sizeof(*m));
    if (!m) return SCE_KERNEL_ERROR_NO_MEMORY;
    MutexHandle *handle=calloc(1,sizeof(*handle));
    if (!handle) { free(m);return SCE_KERNEL_ERROR_NO_MEMORY; }
    m->uid=SceSysmem_get_next_uid();
    if (m->uid<=0) { free(handle);free(m);return SCE_KERNEL_ERROR_NO_MEMORY; }
    SceUID uid=m->uid;
    m->named=true;m->work=&m->named_work;m->references=1;m->handles=1;
    handle->uid=uid;handle->mutex=m;
    m->owner=count ? thread->uid : 0;m->count=count;m->attr=attr;
    strncpy(m->name,name,sizeof(m->name)-1);
    mutexLock(&lw_lock);
    publish_lwmutex(m,false);m->next=lw_mutexes;lw_mutexes=m;
    handle->next=mutex_handles;mutex_handles=handle;
    mutexUnlock(&lw_lock);
    return uid;
}
EXPORT(SceThreadmgr,0x92667AE5,SceUID,_sceKernelCreateMutex,const char *name,SceUInt attr,
       int count,SceKernelMutexOptParam *option)
{ return sceKernelCreateMutex(name,attr,count,option); }
static int lock_named_mutex(SceUID uid,int count,unsigned int *timeout,bool only_try,uintptr_t caller)
{
    if (count<=0) return SCE_KERNEL_ERROR_ILLEGAL_COUNT;
    VitaThreadInfo *thread=SceKernelThreadMgr_get_thread_info();
    if (!thread || thread->uid<=0) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    uint64_t start=armGetSystemTick(),duration=timeout ? (uint64_t)*timeout*1000 : UINT64_MAX;
    mutexLock(&lw_lock);
    LwMutex *m=find_named_mutex(uid);
    int result=m ? acquire_lwmutex_locked(m,thread,count,only_try,start,duration,timeout!=NULL,caller)
                 : (int)SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID;
    if (timeout) {
        uint64_t elapsed=armTicksToNs(armGetSystemTick()-start);
        *timeout=elapsed>=duration ? 0 : (unsigned int)((duration-elapsed)/1000);
    }
    mutexUnlock(&lw_lock);
    return named_mutex_result(result);
}
EXPORT(SceLibKernel,0x1D8D7945,int,sceKernelLockMutex,SceUID uid,int count,unsigned int *timeout)
{ return lock_named_mutex(uid,count,timeout,false,(uintptr_t)__builtin_return_address(0)); }
EXPORT(SceThreadmgr,0x7FA945AD,int,_sceKernelLockMutex,SceUID uid,int count,unsigned int *timeout)
{ return lock_named_mutex(uid,count,timeout,false,(uintptr_t)__builtin_return_address(0)); }
EXPORT(SceThreadmgr,0x72FC1F54,int,sceKernelTryLockMutex,SceUID uid,int count)
{ return lock_named_mutex(uid,count,NULL,true,(uintptr_t)__builtin_return_address(0)); }
EXPORT(SceThreadmgr,0x1A372EC8,int,sceKernelUnlockMutex,SceUID uid,int count)
{
    if (count<=0) return SCE_KERNEL_ERROR_ILLEGAL_COUNT;
    VitaThreadInfo *thread=SceKernelThreadMgr_get_thread_info();
    if (!thread || thread->uid<=0) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    mutexLock(&lw_lock);
    LwMutex *m=find_named_mutex(uid);
    int result=m ? unlock_mutex_record_locked(m,thread,count) : (int)SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID;
    mutexUnlock(&lw_lock);
    return named_mutex_result(result);
}
static int close_mutex_handle(SceUID uid,bool opened)
{
    mutexLock(&lw_lock);
    MutexHandle **link=&mutex_handles;
    while (*link && (*link)->uid!=uid) link=&(*link)->next;
    MutexHandle *h=*link;
    int result=SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID;
    if (h && (h->opened==opened || v2h_process_sdk_version()<0x03100000u)) {
        LwMutex *m=h->mutex;
        *link=h->next;free(h);result=0;
        if (!--m->handles) {
            LwMutex **record=&lw_mutexes;
            while (*record!=m) record=&(*record)->next;
            delete_mutex_record_locked(record);
        }
    }
    mutexUnlock(&lw_lock);
    return result;
}

EXPORT(SceThreadmgr,0xCB78710D,int,sceKernelDeleteMutex,SceUID uid)
{ return close_mutex_handle(uid,false); }

EXPORT(SceThreadmgr,0x03E23AF6,int,sceKernelCloseMutex,SceUID uid)
{ return close_mutex_handle(uid,true); }

EXPORT(SceThreadmgr,0x52E17182,int,sceKernelOpenMutex,const char *name)
{
    if (!name) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    if (strnlen(name,32)==32) return SCE_KERNEL_ERROR_UID_NAME_TOO_LONG;
    MutexHandle *h=calloc(1,sizeof(*h));
    if (!h) return SCE_KERNEL_ERROR_NO_MEMORY;
    mutexLock(&lw_lock);
    LwMutex *m=lw_mutexes;
    while (m && (!m->named || !(m->attr&SCE_KERNEL_ATTR_OPENABLE) || strcmp(m->name,name))) m=m->next;
    int result=SCE_KERNEL_ERROR_UID_CANNOT_FIND_BY_NAME;
    if (m) {
        /* The base UID retains one count; the native byte counter caps at240. */
        if (m->handles>=239) result=SCE_KERNEL_ERROR_UID_MAX_OPEN;
        else {
            SceUID uid=SceSysmem_get_next_uid();
            if (uid<=0) result=SCE_KERNEL_ERROR_NO_MEMORY;
            else {
                h->uid=uid;h->mutex=m;h->opened=true;
                h->next=mutex_handles;mutex_handles=h;++m->handles;
                result=uid;h=NULL;
            }
        }
    }
    mutexUnlock(&lw_lock);
    free(h);return result;
}

/* Share lw_lock with mutex ownership: publishing the waiter and dropping one
 * mutex count must be atomic with respect to both unlock and signal. */
typedef struct LwCond {
    struct LwCond *next;
    SceKernelLwCondWork *work;
    LwMutex *mutex;
    SceUID uid;
    unsigned int attr, references;
    LwWaiter *waiters;
    bool named;
} LwCond;
static LwCond *lw_conditions;

static int validate_cond_work(SceKernelLwCondWork *work)
{
    if (!work) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    return (uintptr_t)work % _Alignof(SceKernelLwCondWork)
        ? SCE_KERNEL_ERROR_ILLEGAL_ALIGNMENT : 0;
}

static LwCond *find_lwcond(SceKernelLwCondWork *work)
{
    for (LwCond *c=lw_conditions;c;c=c->next) if (!c->named && c->work==work) return c;
    return NULL;
}

static LwCond *find_named_cond(SceUID uid)
{
    for (LwCond *c=lw_conditions;c;c=c->next) if (c->named && c->uid==uid) return c;
    return NULL;
}
static int named_cond_result(int result)
{
    switch ((uint32_t)result) {
    case SCE_KERNEL_ERROR_LW_COND_ERROR: return SCE_KERNEL_ERROR_COND_ERROR;
    case SCE_KERNEL_ERROR_UNKNOWN_LW_COND_ID: return SCE_KERNEL_ERROR_UNKNOWN_COND_ID;
    case SCE_KERNEL_ERROR_WAIT_DELETE_LW_MUTEX: return SCE_KERNEL_ERROR_WAIT_DELETE_MUTEX;
    case SCE_KERNEL_ERROR_WAIT_DELETE_LW_COND: return SCE_KERNEL_ERROR_WAIT_DELETE_COND;
    default: return named_mutex_result(result);
    }
}

static void release_lwcond_locked(LwCond *c)
{
    if (--c->references) return;
    if (--c->mutex->references==0) free(c->mutex);
    free(c);
}

static void finish_cond_waiter(LwWaiter *waiter, int result)
{
    waiter->result=result;
    waiter->done=true;
    condvarWakeAll(&waiter->condition);
}

static void delete_lwmutex_conditions(LwMutex *m)
{
    for (LwCond *c=lw_conditions;c;c=c->next) if (c->mutex==m)
        for (LwWaiter *w=c->waiters;w;w=w->next) if (!w->done)
            finish_cond_waiter(w,SCE_KERNEL_ERROR_WAIT_DELETE_LW_MUTEX);
}

EXPORT(SceLibKernel, 0x48C7EAE6, int, sceKernelCreateLwCond, SceKernelLwCondWork *work,
       const char *name, unsigned int attr, SceKernelLwMutexWork *mutex_work,
       const SceKernelLwCondOptParam *option)
{
    int result=validate_cond_work(work);
    if (result) return result;
    if (!name) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    result=validate_work(mutex_work);
    if (result) return result;
    if (attr & ~SCE_KERNEL_ATTR_THREAD_PRIO) return SCE_KERNEL_ERROR_ILLEGAL_ATTR;
    if (option && option->size!=sizeof(*option)) return SCE_KERNEL_ERROR_INVALID_ARGUMENT_SIZE;
    LwCond *c=calloc(1,sizeof(*c));
    if (!c) return SCE_KERNEL_ERROR_NO_MEMORY;
    mutexLock(&lw_lock);
    LwMutex *m=find_lwmutex(mutex_work);
    if (!m) result=SCE_KERNEL_ERROR_UNKNOWN_LW_MUTEX_ID;
    else if (find_lwcond(work)) result=SCE_KERNEL_ERROR_INVALID_ARGUMENT;
    else {
        c->work=work;c->mutex=m;c->uid=SceSysmem_get_next_uid();
        c->attr=attr;c->references=1;
        ++m->references;
        memset(work,0,sizeof(*work));
        /* VitaSDK defines 16 bytes; only the first word is the kernel UID. */
        memcpy(work,&c->uid,sizeof(c->uid));
        c->next=lw_conditions;lw_conditions=c;
        result=0;
    }
    mutexUnlock(&lw_lock);
    if (result) free(c);
    return result;
}

static int delete_cond(SceKernelLwCondWork *work, SceUID uid, bool named)
{
    int result=named ? 0 : validate_cond_work(work);
    if (result) return result;
    mutexLock(&lw_lock);
    LwCond **link=&lw_conditions;
    while (*link && ((*link)->named!=named || (named ? (*link)->uid!=uid : (*link)->work!=work))) link=&(*link)->next;
    LwCond *c=*link;
    result=c ? 0 : SCE_KERNEL_ERROR_UNKNOWN_LW_COND_ID;
    if (c) {
        *link=c->next;
        if (!named) { SceUID deleted=-1;memcpy(work,&deleted,sizeof(deleted)); }
        for (LwWaiter *w=c->waiters;w;w=w->next) if (!w->done)
            finish_cond_waiter(w,SCE_KERNEL_ERROR_WAIT_DELETE_LW_COND);
        release_lwcond_locked(c);
    }
    mutexUnlock(&lw_lock);
    return result;
}

static int signal_cond(SceKernelLwCondWork *work, SceUID uid, bool named, bool all, SceUID target)
{
    int result=named ? 0 : validate_cond_work(work);
    if (result) return result;
    mutexLock(&lw_lock);
    LwCond *c=named ? find_named_cond(uid) : find_lwcond(work);
    result=c ? 0 : SCE_KERNEL_ERROR_UNKNOWN_LW_COND_ID;
    if (c) for (LwWaiter *w=c->waiters;w;w=w->next) {
        if (w->done || (target && w->owner!=target)) continue;
        finish_cond_waiter(w,0);
        if (!all) break;
    }
    mutexUnlock(&lw_lock);
    return result;
}

EXPORT(SceLibKernel, 0x3AC63B9A, int, sceKernelSignalLwCond, SceKernelLwCondWork *work)
{ return signal_cond(work,0,false,false,0); }
EXPORT(SceLibKernel, 0xE5241A0C, int, sceKernelSignalLwCondAll, SceKernelLwCondWork *work)
{ return signal_cond(work,0,false,true,0); }
EXPORT(SceLibKernel, 0xFC1A48EB, int, sceKernelSignalLwCondTo, SceKernelLwCondWork *work,
       SceUID target)
{
    if (target<=0) return SCE_KERNEL_ERROR_ILLEGAL_THREAD_ID;
    return signal_cond(work,0,false,false,target);
}

static int wait_cond(SceKernelLwCondWork *work, SceUID uid, bool named, unsigned int *timeout)
{
    int result=named ? 0 : validate_cond_work(work);
    if (result) return result;
    VitaThreadInfo *thread=SceKernelThreadMgr_get_thread_info();
    if (!thread || thread->uid<=0) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    uint64_t start=armGetSystemTick();
    uint64_t duration=timeout ? (uint64_t)*timeout*1000 : UINT64_MAX;
    mutexLock(&lw_lock);
    LwCond *c=named ? find_named_cond(uid) : find_lwcond(work);
    if (!c) { result=SCE_KERNEL_ERROR_UNKNOWN_LW_COND_ID;goto done; }
    LwMutex *m=c->mutex;
    if (m->deleted) { result=SCE_KERNEL_ERROR_WAIT_DELETE_LW_MUTEX;goto done; }
    if (!m->count || m->owner!=thread->uid) {
        result=SCE_KERNEL_ERROR_LW_MUTEX_NOT_OWNED;goto done;
    }
    LwWaiter waiter={.owner=thread->uid,.priority=thread->priority};
    condvarInit(&waiter.condition);
    ++c->references;
    LwWaiter **tail=&c->waiters;
    while (*tail && ((*tail)->done || !(c->attr & SCE_KERNEL_ATTR_THREAD_PRIO) ||
                     (*tail)->priority<=waiter.priority)) tail=&(*tail)->next;
    waiter.next=*tail;*tail=&waiter;
    --m->count;
    handoff_lwmutex(m);
    publish_lwmutex(m,false);
    while (!waiter.done) {
        uint64_t elapsed=armTicksToNs(armGetSystemTick()-start);
        if (timeout && elapsed>=duration) { waiter.result=SCE_KERNEL_ERROR_WAIT_TIMEOUT;break; }
        Result res=condvarWaitTimeout(&waiter.condition,&lw_lock,
                                      timeout ? duration-elapsed : UINT64_MAX);
        if (R_FAILED(res) && res!=0xEA01 && !waiter.done) {
            waiter.result=SCE_KERNEL_ERROR_LW_COND_ERROR;break;
        }
    }
    LwWaiter **link=&c->waiters;
    while (*link!=&waiter) link=&(*link)->next;
    *link=waiter.next;
    result=waiter.result;
    /* As in the pinned Vita3K reference, errors return without reacquisition;
     * a signal reacquires one count using the remaining original timeout. */
    if (!result) {
        result=acquire_lwmutex_locked(m,thread,1,false,start,duration,timeout!=NULL,(uintptr_t)__builtin_return_address(0));
        if ((uint32_t)result==SCE_KERNEL_ERROR_WAIT_DELETE)
            result=SCE_KERNEL_ERROR_WAIT_DELETE_LW_MUTEX;
    }
    release_lwcond_locked(c);
done:
    if (timeout) {
        uint64_t elapsed=armTicksToNs(armGetSystemTick()-start);
        *timeout=elapsed>=duration ? 0 : (unsigned int)((duration-elapsed)/1000);
    }
    mutexUnlock(&lw_lock);
    return result;
}

EXPORT(SceLibKernel,0x721F6CB3,int,sceKernelDeleteLwCond,SceKernelLwCondWork *work)
{ return delete_cond(work,0,false); }
EXPORT(SceLibKernel,0xE1878282,int,sceKernelWaitLwCond,SceKernelLwCondWork *work,unsigned int *timeout)
{ return wait_cond(work,0,false,timeout); }

EXPORT(SceLibKernel,0x50572FDA,SceUID,sceKernelCreateCond,const char *name,SceUInt attr,
       SceUID mutex_uid,const SceKernelCondOptParam *option)
{
    if (!name) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    if (attr & ~SCE_KERNEL_ATTR_THREAD_PRIO) return SCE_KERNEL_ERROR_ILLEGAL_ATTR;
    if (option && option->size!=sizeof(*option)) return SCE_KERNEL_ERROR_INVALID_ARGUMENT_SIZE;
    LwCond *c=calloc(1,sizeof(*c));
    if (!c) return SCE_KERNEL_ERROR_NO_MEMORY;
    mutexLock(&lw_lock);
    LwMutex *m=find_named_mutex(mutex_uid);
    int result=SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID;
    if (m) {
        c->uid=SceSysmem_get_next_uid();
        if (c->uid<=0) result=SCE_KERNEL_ERROR_NO_MEMORY;
        else {
            c->named=true;c->mutex=m;c->attr=attr;c->references=1;
            ++m->references;
            c->next=lw_conditions;lw_conditions=c;
            result=c->uid;
        }
    }
    mutexUnlock(&lw_lock);
    if (result<0) free(c);
    return result;
}
EXPORT(SceThreadmgr,0xCC14FA59,SceUID,_sceKernelCreateCond,const char *name,SceUInt attr,
       SceUID mutex_uid,const SceKernelCondOptParam *option)
{ return sceKernelCreateCond(name,attr,mutex_uid,option); }
EXPORT(SceLibKernel,0xC88D44AD,int,sceKernelWaitCond,SceUID uid,unsigned int *timeout)
{ return named_cond_result(wait_cond(NULL,uid,true,timeout)); }
EXPORT(SceThreadmgr,0x040795C7,int,_sceKernelWaitCond,SceUID uid,unsigned int *timeout)
{ return sceKernelWaitCond(uid,timeout); }
EXPORT(SceThreadmgr,0x879E6EBD,int,sceKernelDeleteCond,SceUID uid)
{ return named_cond_result(delete_cond(NULL,uid,true)); }
EXPORT(SceThreadmgr,0x6ED2E2DC,int,sceKernelSignalCond,SceUID uid)
{ return named_cond_result(signal_cond(NULL,uid,true,false,0)); }
EXPORT(SceThreadmgr,0xC2E7AC22,int,sceKernelSignalCondAll,SceUID uid)
{ return named_cond_result(signal_cond(NULL,uid,true,true,0)); }
EXPORT(SceThreadmgr,0x1269F4EC,int,sceKernelSignalCondTo,SceUID uid,SceUID target)
{
    if (target<=0) return SCE_KERNEL_ERROR_ILLEGAL_THREAD_ID;
    return named_cond_result(signal_cond(NULL,uid,true,false,target));
}
