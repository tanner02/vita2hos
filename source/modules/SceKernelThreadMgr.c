#include <m-dict.h>
#include <psp2/kernel/error.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/threadmgr/signal.h>
#include <psp2/kernel/cpu.h>
#include <stdlib.h>
#include <switch.h>
#include "guest_cleanup.h"

#include "log.h"
#include "module.h"
#include "util.h"
#include "guest_tp_plan.h"
#include "media_probe.h"

#include "modules/SceKernelThreadMgr.h"
#include "modules/SceLibKernel.h"
#include "modules/SceSysmem.h"

#ifdef __SWITCH__
/* libnx32 declares a 32-bit mask, but its raw SVC stub forwards r0-r3 and
 * Horizon consumes a 64-bit mask in r2:r3. This ABI-correct alias ensures
 * the upper half is initialized instead of passing a caller-clobbered r3. */
extern Result hos_thread_set_core_mask(Handle, s32, u64) __asm__("svcSetThreadCoreMask");
#else
#define hos_thread_set_core_mask svcSetThreadCoreMask
#endif

#define SCE_KERNEL_HIGHEST_PRIORITY_USER               64
#define SCE_KERNEL_LOWEST_PRIORITY_USER                191
#define SCE_KERNEL_DEFAULT_PRIORITY                    ((SceInt32)0x10000100)
#define SCE_KERNEL_DEFAULT_PRIORITY_GAME_APP           160
#define SCE_KERNEL_DEFAULT_PRIORITY_USER               SCE_KERNEL_DEFAULT_PRIORITY
#define SCE_KERNEL_THREAD_STACK_SIZE_DEFAULT_USER_MAIN (256 * 1024)
#define SCE_KERNEL_TLS_SIZE                            GUEST_KERNEL_TLS_SIZE

#define HOS_HIGHEST_PRIORITY 28
#define HOS_LOWEST_PRIORITY  59
#define MAIN_EXIT_JOIN_GRACE_NS UINT64_C(100000000)
#define GUEST_NATIVE_STACK_MIN (1024U * 1024U)

static s32 g_vita_thread_info_tls_slot_id;
static GuestTlsTemplate g_main_tls; /* Borrowed from the live process image. */
static bool g_retarget_thread_pointer;

DICT_DEF2(vita_thread_info_dict, SceUID, M_DEFAULT_OPLIST, VitaThreadInfo *, M_POD_OPLIST)
static vita_thread_info_dict_t g_vita_thread_infos;
static RwLock g_vita_thread_infos_lock;
static bool g_thread_shutdown; /* Protected by the registry lock. */

static inline int resolve_vita_priority(int priority)
{
    if ((priority & SCE_KERNEL_DEFAULT_PRIORITY) == SCE_KERNEL_DEFAULT_PRIORITY)
        priority = SCE_KERNEL_DEFAULT_PRIORITY_GAME_APP + (priority & ~SCE_KERNEL_DEFAULT_PRIORITY);

    if ((priority < SCE_KERNEL_HIGHEST_PRIORITY_USER) ||
        (priority > SCE_KERNEL_LOWEST_PRIORITY_USER))
        return SCE_KERNEL_ERROR_ILLEGAL_PRIORITY;

    return priority;
}

static inline int vita_priority_to_hos_priority(int priority)
{
    priority = resolve_vita_priority(priority);
    if (priority < 0) return priority;
    return HOS_HIGHEST_PRIORITY +
           ((priority - SCE_KERNEL_HIGHEST_PRIORITY_USER) *
            (HOS_LOWEST_PRIORITY - HOS_HIGHEST_PRIORITY)) /
               (SCE_KERNEL_LOWEST_PRIORITY_USER - SCE_KERNEL_HIGHEST_PRIORITY_USER);
}

static VitaThreadInfo *get_thread_info_for_uid(SceUID thid)
{
    VitaThreadInfo *ti;
    VitaThreadInfo **entry;

    rwlockReadLock(&g_vita_thread_infos_lock);
    entry = vita_thread_info_dict_get(g_vita_thread_infos, thid);
    ti = entry ? *entry : NULL;
    rwlockReadUnlock(&g_vita_thread_infos_lock);

    return ti;
}

#ifdef __SWITCH__
static uint32_t probe_pause(void *handle)
{return svcSetThreadActivity((Handle)(uintptr_t)handle,ThreadActivity_Paused);}
extern Result v2h_get_native_thread_context(void *context,Handle thread);
static uint32_t probe_read(void *handle,void *context)
{return v2h_get_native_thread_context(context,(Handle)(uintptr_t)handle);}
static uint32_t probe_resume(void *handle)
{return svcSetThreadActivity((Handle)(uintptr_t)handle,ThreadActivity_Runnable);}
#endif
int SceKernelThreadMgr_probe_context(uint32_t uid,NativeThreadSample *out)
{
    *out=(NativeThreadSample){0};
#ifdef __SWITCH__
    int result=-1;
    rwlockReadLock(&g_vita_thread_infos_lock);
    VitaThreadInfo **entry=vita_thread_info_dict_get(g_vita_thread_infos,(SceUID)uid);
    if(entry && atomic_load(&(*entry)->started) && !atomic_load(&(*entry)->completed)) {
        /* Keep the UID record and its owned native handle alive through resume.
         * No guest memory/code dereference, file IO or logging under this lock. */
        NativeThreadContextOps ops={probe_pause,probe_read,probe_resume,(void *)(uintptr_t)(*entry)->thread.handle,true};
        native_thread_capture(&ops,out);result=0;
    }
    rwlockReadUnlock(&g_vita_thread_infos_lock);return result;
#else
    (void)uid;return -1;
#endif
}

static void NORETURN thread_entry_wrapper(void *arg)
{
    VitaThreadInfo *ti = arg;
    int ret;

    threadTlsSet(g_vita_thread_info_tls_slot_id, ti);

    uintptr_t previous=0;
    bool retarget=g_retarget_thread_pointer;
    if (retarget) previous=guest_tp_exchange((uintptr_t)ti->vita_user_tls);
    thread_events_dispatch(VITA_THREAD_EVENT_START,ti->uid,&ti->event_frames);
    ret = ti->entry(ti->arglen, ti->argp);
    SceKernelThreadMgr_prepare_current_exit(ret);
    if (retarget) guest_tp_exchange(previous);

    LOG("Thread 0x%x returned with: 0x%x", ti->uid, ret);

    threadExit();
}

static SceUID create_thread_with_affinity(const char *name, SceKernelThreadEntry entry, int initPriority,
                            SceSize stackSize,int affinity)
{
    VitaThreadInfo *ti;
    Result res;
    int priority = vita_priority_to_hos_priority(initPriority);

    if (priority < 0)
        return priority;
    if (affinity & ~SCE_KERNEL_CPU_MASK_USER_ALL)
        return SCE_KERNEL_ERROR_ILLEGAL_CPU_AFFINITY_MASK;
    if (!name || !entry)
        return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    if (!stackSize || stackSize > UINT32_MAX - 0xfff)
        return SCE_KERNEL_ERROR_ILLEGAL_STACK_SIZE;
    /* Guest entry and native HLE/compiler code share this stack. A Vita-sized
     * worker stack can overflow while SPIRV-Cross formats a shader, even when
     * the guest itself stays within its original budget. Thread-info reports
     * the actual native allocation; larger guest requests remain intact. */
    size_t native_stack_size = stackSize < GUEST_NATIVE_STACK_MIN ?
        GUEST_NATIVE_STACK_MIN : stackSize;

    /* Guest user-core bits map to the three application cores. Resolve the
     * native process permissions before allocating or publishing a thread;
     * an hbloader host can expose fewer cores than our standalone title. */
    u64 allowed_cores = 0;
    res = svcGetInfo(&allowed_cores, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    if (R_FAILED(res))
        return SCE_KERNEL_ERROR_THREAD_ERROR;
    u32 native_mask = (u32)(allowed_cores & 7);
    if (affinity) {
        u32 requested = (u32)affinity >> 16;
        if ((requested & native_mask) != requested)
            return SCE_KERNEL_ERROR_ILLEGAL_CPU_AFFINITY_MASK;
        native_mask = requested;
    }
    if (!native_mask)
        return SCE_KERNEL_ERROR_ILLEGAL_CPU_AFFINITY_MASK;
    int preferred_core = 0;
    while (!(native_mask & (1U << preferred_core)))
        ++preferred_core;

    rwlockWriteLock(&g_vita_thread_infos_lock);
    if(g_thread_shutdown) {
        rwlockWriteUnlock(&g_vita_thread_infos_lock);
        return SCE_KERNEL_ERROR_THREAD_ERROR;
    }
    ti = malloc(sizeof(*ti));
    if (!ti) {
        LOG("Could not allocate thread info for thread \"%s\"", name);
        rwlockWriteUnlock(&g_vita_thread_infos_lock);
        return SCE_KERNEL_ERROR_NO_MEMORY;
    }

    memset(ti, 0, sizeof(*ti));
    ueventCreate(&ti->signal_event,true); /* auto-reset: one pending signal */
    atomic_init(&ti->signal_pending,false);
    atomic_init(&ti->started, false);
    atomic_init(&ti->completed, false);
    atomic_init(&ti->return_status, 0);
    ti->uid = SceSysmem_get_next_uid();
    strncpy(ti->name, name, sizeof(ti->name) - 1);
    ti->entry = entry;
    atomic_init(&ti->priority, resolve_vita_priority(initPriority));
    ti->initial_priority = atomic_load(&ti->priority);
    ti->affinity_mask=affinity;
    ti->vita_tls = guest_tls_allocate(&g_main_tls);
    if (!ti->vita_tls) {
        free(ti);
        rwlockWriteUnlock(&g_vita_thread_infos_lock);
        return SCE_KERNEL_ERROR_NO_MEMORY;
    }
    ti->vita_user_tls = guest_tls_user_area(ti->vita_tls);
    ti->vita_tls[9] = affinity; /* Pinned guest kernel TLS affinity slot. */
    ti->vita_tls[8] = atomic_load(&ti->priority); /* Pinned kernel TLS priority slot. */

    res = threadCreate(&ti->thread, thread_entry_wrapper, ti, NULL, native_stack_size, priority,
                       preferred_core);
    if (R_FAILED(res)) {
        LOG("Error creating thread: 0x%" PRIx32, res);
        free(ti->vita_tls);
        free(ti);
        rwlockWriteUnlock(&g_vita_thread_infos_lock);
        return SCE_KERNEL_ERROR_THREAD_ERROR;
    }

    res = hos_thread_set_core_mask(ti->thread.handle, preferred_core, (u64)native_mask);
    if (R_FAILED(res)) {
        LOG("Error configuring thread core mask 0x%x: 0x%" PRIx32, native_mask, res);
        threadClose(&ti->thread);
        free(ti->vita_tls);
        free(ti);
        rwlockWriteUnlock(&g_vita_thread_infos_lock);
        return SCE_KERNEL_ERROR_THREAD_ERROR;
    }

    LOG("Created thread \"%s\", thid: 0x%x, native core=%d mask=0x%x guest_stack=0x%x native_stack=0x%zx",
        name, ti->uid, preferred_core, native_mask, (unsigned)stackSize, native_stack_size);
#ifdef __SWITCH__
    /* Atmosphere reports the native kernel ID, not the guest UID above.
     * Record the relation before starting the thread so an immediate crash
     * can be attributed without guessing from creation order. */
    u64 native_id = 0;
    Result id_result = svcGetThreadId(&native_id, ti->thread.handle);
    LOG("Guest thread mapping: uid=0x%x native=0x%" PRIx64 " name=\"%s\" entry=%p "
        "kernel_tls=%p user_tls=%p tls_filesz=0x%x tls_memsz=0x%x id_result=0x%x",
        ti->uid, native_id, ti->name, (void *)ti->entry, ti->vita_tls, ti->vita_user_tls,
        g_main_tls.filesz, g_main_tls.memsz, id_result);
#endif

    vita_thread_info_dict_set_at(g_vita_thread_infos, ti->uid, ti);
    rwlockWriteUnlock(&g_vita_thread_infos_lock);

    return ti->uid;
}

static SceUID create_thread(const char *name,SceKernelThreadEntry entry,int priority,SceSize stack)
{ return create_thread_with_affinity(name,entry,priority,stack,0); }

static int start_thread_locked(SceUID thid, SceSize arglen, void *argp)
{
    VitaThreadInfo **record=vita_thread_info_dict_get(g_vita_thread_infos,thid);
    VitaThreadInfo *ti=record ? *record : NULL;
    Result res;

    if (!ti)
        return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;

    if (arglen && !argp)
        return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    bool expected = false;
    if (!atomic_compare_exchange_strong(&ti->started, &expected, true))
        return SCE_KERNEL_ERROR_NOT_DORMANT;

    if (arglen && argp) {
        ti->argp = malloc(arglen);
        if (!ti->argp) {
            atomic_store(&ti->started, false);
            return SCE_KERNEL_ERROR_NO_MEMORY;
        }

        memcpy(ti->argp, argp, arglen);
        ti->arglen = arglen;
    }

    res = threadStart(&ti->thread);
    if (R_FAILED(res)) {
        LOG("Error starting thread 0x%x: 0x%" PRIx32, thid, res);
        free(ti->argp);
        ti->argp = NULL;
        ti->arglen = 0;
        atomic_store(&ti->started, false);
        return SCE_KERNEL_ERROR_THREAD_ERROR;
    }

    return 0;
}

static int start_thread(SceUID thid,SceSize arglen,void *argp)
{
    rwlockWriteLock(&g_vita_thread_infos_lock);
    int result=g_thread_shutdown ? (int)SCE_KERNEL_ERROR_THREAD_ERROR :
        start_thread_locked(thid,arglen,argp);
    rwlockWriteUnlock(&g_vita_thread_infos_lock);
    return result;
}

EXPORT(SceLibKernel, 0xC5C11EE7, SceUID, sceKernelCreateThread, const char *name,
       SceKernelThreadEntry entry, int initPriority, SceSize stackSize, SceUInt attr,
       int cpuAffinityMask, const SceKernelThreadOptParam *option)
{
    return create_thread_with_affinity(name, entry, initPriority, stackSize,cpuAffinityMask);
}

EXPORT(SceThreadmgr, 0x1BBDE3D9, int, sceKernelDeleteThread, SceUID thid)
{
    /* Serialize native-handle close and record reclamation with priority
     * updates. threadClose does not wait for a running thread to terminate. */
    rwlockWriteLock(&g_vita_thread_infos_lock);
    VitaThreadInfo **entry = vita_thread_info_dict_get(g_vita_thread_infos, thid);
    VitaThreadInfo *ti = entry ? *entry : NULL;
    if (!ti) {
        rwlockWriteUnlock(&g_vita_thread_infos_lock);
        return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    }
    if(atomic_load(&ti->started) &&
       (!atomic_load(&ti->completed) || R_FAILED(waitSingle(waiterForThread(&ti->thread),0)))) {
        rwlockWriteUnlock(&g_vita_thread_infos_lock);
        return SCE_KERNEL_ERROR_NOT_DORMANT;
    }
    Result res = threadClose(&ti->thread);
    if (R_FAILED(res)) {
        rwlockWriteUnlock(&g_vita_thread_infos_lock);
        LOG("Error closing thread 0x%x exit: 0x%" PRIx32, thid, res);
        return SCE_KERNEL_ERROR_THREAD_ERROR;
    }
    vita_thread_info_dict_erase(g_vita_thread_infos, thid);
    free(ti->argp);
    free(ti->vita_tls);
    free(ti);
    rwlockWriteUnlock(&g_vita_thread_infos_lock);
    LOG("Deleted thread 0x%x", thid);

    return 0;
}

EXPORT(SceLibKernel, 0xF08DE149, int, sceKernelStartThread, SceUID thid, SceSize arglen, void *argp)
{
    return start_thread(thid, arglen, argp);
}

EXPORT(SceThreadmgrCoredumpTime, 0x0C8A38E1, int NORETURN, sceKernelExitThread, int status)
{
    SceKernelThreadMgr_prepare_current_exit(status);
    threadExit();
}

void SceKernelThreadMgr_prepare_current_exit(int status)
{
    VitaThreadInfo *ti=SceKernelThreadMgr_get_thread_info();
    if (!ti) { guest_cleanup_abandon();return; }
    ti->return_status=status;
    if (!ti->exit_notified) {
        ti->exit_notified=true;
        thread_events_dispatch(VITA_THREAD_EVENT_EXIT,ti->uid,&ti->event_frames);
    }
    thread_events_abandon(&ti->event_frames);
    guest_cleanup_abandon();
    atomic_store(&ti->completed, true);
}

EXPORT(SceLibKernel, 0x6D8C0F13, SceUID, sceKernelRegisterThreadEventHandler,
       const char *name,SceUID target,SceInt32 mask,VitaThreadEventHandler handler,void *common)
{
    if (target!=VITA_THREAD_EVENT_PROCESS_ALL && !get_thread_info_for_uid(target))
        return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    return thread_events_register(name,target,mask,handler,common);
}

EXPORT(SceThreadmgr, 0x2C8ED6F0, SceUID, sceKernelUnregisterThreadEventHandler,SceUID uid)
{ return thread_events_unregister(uid); }

EXPORT(SceThreadmgr, 0xCE6B49D8, SceUID, _sceKernelRegisterThreadEventHandler,
       const char *name,SceUID target,SceUInt32 mask,const VitaThreadEventOptions *option)
{
    if (!option) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    return sceKernelRegisterThreadEventHandler(name,target,(SceInt32)mask,option->handler,option->common);
}

EXPORT(SceThreadmgr, 0x1D17DECF, int NORETURN, sceKernelExitDeleteThread, int status)
{
    sceKernelExitThread(status);
    // TODO: Delete
}

EXPORT(SceLibKernel, 0xDDB395A9, int, sceKernelWaitThreadEnd, SceUID thid, int *stat,
       SceUInt *timeout)
{
    VitaThreadInfo *ti = get_thread_info_for_uid(thid);
    uint64_t ns;
    Result res;

    if (!ti)
        return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;

    if (!timeout)
        ns = UINT64_MAX;
    else
        ns = *timeout * 1000ull;

    res = waitSingle(waiterForThread(&ti->thread), ns);
    if (R_FAILED(res)) {
        LOG("Error waiting for thread 0x%x exit: 0x%" PRIx32, thid, res);
        return res == 0xEA01 ? SCE_KERNEL_ERROR_WAIT_TIMEOUT : SCE_KERNEL_ERROR_THREAD_ERROR;
    }

    if (stat)
        *stat = ti->return_status;

    return 0;
}

int SceKernelThreadMgr_run_module_start(SceKernelThreadEntry entry)
{
    VitaThreadInfo *parent=SceKernelThreadMgr_get_thread_info();
    if (!parent) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    SceUID uid=create_thread_with_affinity("<module_start>",entry,parent->priority,
                             SCE_KERNEL_THREAD_STACK_SIZE_DEFAULT_USER_MAIN,parent->affinity_mask);
    if (uid<0) return uid;
    int result=start_thread(uid,0,NULL);
    if (result<0) {
        sceKernelDeleteThread(uid);
        return result;
    }
    int status;
    while ((result=sceKernelWaitThreadEnd(uid,&status,NULL))<0) {
        LOG("Module-start thread 0x%x join failed: 0x%x; retaining live process",uid,result);
        svcSleepThread(1000000);
    }
    result=sceKernelDeleteThread(uid);
    /* ExitProcess from a dependency has already awakened the host waiter.
     * End the parent startup thread too, rather than entering another module
     * or main while the host is waiting to reclaim this process. */
    if (SceLibKernel_process_exit_requested())
        sceKernelExitThread(SceLibKernel_get_process_exit_res());
    return result<0 ? result : status;
}

int SceKernelThreadMgr_main_entry(SceKernelThreadEntry entry, int args, void *argp)
{
    return SceKernelThreadMgr_main_entry_configured(entry,args,argp,NULL);
}

int SceKernelThreadMgr_main_entry_configured(SceKernelThreadEntry entry, int args, void *argp,
                                             const LoadProcessParameters *parameters)
{
    SceUID thid;
    UEvent *process_exit_event;
    int ret;
    Result res;

    int priority=parameters && parameters->has_main_priority ? parameters->main_priority :
        SCE_KERNEL_DEFAULT_PRIORITY_USER;
    uint32_t stack=parameters && parameters->has_main_stack_size ? parameters->main_stack_size :
        SCE_KERNEL_THREAD_STACK_SIZE_DEFAULT_USER_MAIN;
    if (!stack || stack > UINT32_MAX-0xfff) return SCE_KERNEL_ERROR_ILLEGAL_SIZE;
    LOG("Main guest thread priority=0x%x stack=0x%x",priority,stack);
    thid = create_thread("<main>", entry, priority, stack);
    if (thid < 0)
        return thid;

    ret = start_thread(thid, args, argp);
    if (ret < 0) {
        sceKernelDeleteThread(thid);
        return SCE_KERNEL_ERROR_THREAD_ERROR;
    }

    process_exit_event = SceLibKernel_get_process_exit_uevent();

    res = waitSingle(waiterForUEvent(process_exit_event), -1);
    if (R_FAILED(res)) {
        LOG("Error waiting for the process to finish: 0x%" PRIx32, res);
        return -1;
    }

    /* A worker may request ExitProcess while main is still waiting on work.
     * Give normal main-thread exit a short grace period, never an unbounded
     * join. Pin its native handle against concurrent DeleteThread while waiting.
     * The bootstrap checks every thread before any guest/GPU/TLS reclamation;
     * live threads require whole-process native exit, not forced thread close. */
    rwlockReadLock(&g_vita_thread_infos_lock);
    VitaThreadInfo **main_record = vita_thread_info_dict_get(g_vita_thread_infos, thid);
    res = main_record ? waitSingle(waiterForThread(&(*main_record)->thread), MAIN_EXIT_JOIN_GRACE_NS) : 0;
    rwlockReadUnlock(&g_vita_thread_infos_lock);
    if (R_FAILED(res)) {
        LOG("Process exit: main thread 0x%x not joined: 0x%" PRIx32
            "; retaining record for bootstrap quiescence", thid, res);
    } else {
        int deleted = sceKernelDeleteThread(thid);
        if (deleted < 0 && (uint32_t)deleted != SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID)
            LOG("Process exit: main thread 0x%x cleanup deferred: 0x%x", thid, deleted);
    }

    return SceLibKernel_get_process_exit_res();
}

EXPORT(SceThreadmgr, 0x4B675D05, int, sceKernelDelayThread, SceUInt delay)
{
#ifdef __SWITCH__
    if(media_probe_claim_delay_event())
        media_probe_record("KERNEL_DELAY delay_us=%u caller=0x%08lx",(unsigned)delay,
            (unsigned long)(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)));
#endif
    svcSleepThread((s64)delay * 1000);
    return 0;
}

EXPORT(SceLibKernel, 0xC53A9848, int, sceKernelGetThreadCurrentPriority)
{
    VitaThreadInfo *thread = SceKernelThreadMgr_get_thread_info();
    return thread ? thread->priority : (int)SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
}

/* Vita's kernel exception-selection mask is cached in kernel TLS word 4.
 * These bits name exception classes, not native FPSCR control bits. Do not
 * write them directly into FPSCR (which would change cumulative status).
 * Delivering Vita kernel exception callbacks/traps remains unsupported. */
EXPORT(SceLibKernel, 0xA37A6057, int, sceKernelGetCurrentThreadVfpException, void)
{
    VitaThreadInfo *thread=SceKernelThreadMgr_get_thread_info();
    return thread ? (int)thread->vita_tls[4] : (int)SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
}
EXPORT(SceThreadmgr, 0xCC18FBAE, int, sceKernelChangeThreadVfpException,
       SceUInt32 clear,SceUInt32 set)
{
    if (((clear|set)&~(uint32_t)SCE_KERNEL_VFP_EXCP_ALL) || (clear&set))
        return SCE_KERNEL_ERROR_INVALID_ARGUMENT;
    VitaThreadInfo *thread=SceKernelThreadMgr_get_thread_info();
    if (!thread) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    uint32_t previous=thread->vita_tls[4];
    thread->vita_tls[4]=(previous&~clear)|set;
    /* The pinned implementation returns the previous mask; SDK prose says
     * SCE_OK, so nonzero return behavior still requires firmware validation. */
    return previous;
}

/* Fixed guest ABI: native host pointers must not widen this snapshot. */
typedef struct {
    uint32_t size;
    int32_t process_id;
    char name[32];
    uint32_t attr, status, entry, stack;
    int32_t stack_size, initial_priority, current_priority;
    int32_t initial_affinity, current_affinity, current_cpu, last_cpu;
    uint32_t wait_type;
    int32_t wait_id, exit_status;
    uint64_t run_clocks;
    uint32_t interrupt_preempts, thread_preempts, releases;
    int32_t cpu_changes, notify_callback, reserved;
} GuestThreadSnapshot;
static_assert(sizeof(GuestThreadSnapshot)==128, "Guest thread info ABI");
static_assert(offsetof(GuestThreadSnapshot,entry)==48, "Guest thread entry offset");
static_assert(offsetof(GuestThreadSnapshot,run_clocks)==96, "Guest thread clocks offset");
#if UINTPTR_MAX == UINT32_MAX
static_assert(sizeof(SceKernelThreadInfo)==sizeof(GuestThreadSnapshot), "SDK thread info ABI");
static_assert(offsetof(SceKernelThreadInfo,stack)==52, "SDK thread stack offset");
#endif

EXPORT(SceThreadmgr, 0xB373D8A1, int, _sceKernelGetThreadInfo, SceUID thid,
       SceKernelThreadInfo *info)
{
    VitaThreadInfo *caller=SceKernelThreadMgr_get_thread_info();
    if (!thid) {
        if (!caller) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
        thid=caller->uid;
    }
    rwlockReadLock(&g_vita_thread_infos_lock);
    VitaThreadInfo **entry=vita_thread_info_dict_get(g_vita_thread_infos,thid);
    VitaThreadInfo *thread=entry ? *entry : NULL;
    int result=0;
    uint32_t size;
    if (!thread) result=SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    else if (!info) result=SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    else {
        memcpy(&size,info,sizeof(size));
        if (size!=sizeof(GuestThreadSnapshot)) result=SCE_KERNEL_ERROR_INVALID_ARGUMENT_SIZE;
        else {
            bool completed=atomic_load(&thread->completed);
            GuestThreadSnapshot snapshot={
                .size=sizeof(snapshot), .process_id=sceKernelGetProcessId(),
                .status=completed || !atomic_load(&thread->started) ? SCE_THREAD_DORMANT :
                        (thread==caller ? SCE_THREAD_RUNNING : SCE_THREAD_READY),
                .entry=(uint32_t)(uintptr_t)thread->entry,
                .stack=(uint32_t)(uintptr_t)thread->thread.stack_mirror,
                .stack_size=thread->thread.stack_sz,
                .initial_affinity=thread->affinity_mask,
                .current_affinity=thread->affinity_mask,
                .initial_priority=thread->initial_priority,
                .current_priority=atomic_load(&thread->priority),
                .current_cpu=-1, .last_cpu=-1,
                .exit_status=completed ? atomic_load(&thread->return_status) : 0,
            };
            memcpy(snapshot.name,thread->name,sizeof(snapshot.name));
            memcpy(info,&snapshot,sizeof(snapshot));
        }
    }
    rwlockReadUnlock(&g_vita_thread_infos_lock);
    return result;
}
EXPORT(SceLibKernel, 0x8D9C5461, int, sceKernelGetThreadInfo, SceUID thid,
       SceKernelThreadInfo *info)
{
    return _sceKernelGetThreadInfo(thid,info);
}

/* Priority 0 selects the caller's current priority, even for another target.
 * Keep the Vita value: adjacent Vita priorities may map to one Horizon value. */
EXPORT(SceThreadmgr, 0xC5FFCA61, int, sceKernelChangeThreadPriority2, SceUID thid, int priority)
{
    VitaThreadInfo *caller = SceKernelThreadMgr_get_thread_info();
    if (!thid) {
        if (!caller) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
        thid = caller->uid;
    }
    rwlockWriteLock(&g_vita_thread_infos_lock);
    VitaThreadInfo **entry = vita_thread_info_dict_get(g_vita_thread_infos, thid);
    VitaThreadInfo *target = entry ? *entry : NULL;
    int result;
    if (!target) {
        result = SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    } else if (!priority && !caller) {
        result = SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    } else {
        int resolved = resolve_vita_priority(priority ? priority : atomic_load(&caller->priority));
        if (resolved < 0) {
            result = resolved;
        } else {
            Result native = svcSetThreadPriority(target->thread.handle,
                                                  vita_priority_to_hos_priority(resolved));
            if (R_FAILED(native)) {
                result = SCE_KERNEL_ERROR_THREAD_ERROR;
            } else {
                result = atomic_exchange(&target->priority, resolved);
                target->vita_tls[8] = resolved;
            }
        }
    }
    rwlockWriteUnlock(&g_vita_thread_infos_lock);
    return result;
}

EXPORT(SceThreadmgr, 0xBD0139F2, int, sceKernelChangeThreadPriority, SceUID thid, int priority)
{
    int result = sceKernelChangeThreadPriority2(thid, priority);
    return result < 0 ? result : 0;
}

/* Bundled FIOS imports the syscall NID through SceThreadmgr directly. */
EXPORT(SceThreadmgr,0x01414F0B,int,_sceKernelGetThreadCurrentPriority,void)
{
    return sceKernelGetThreadCurrentPriority();
}

EXPORT(SceThreadmgr, 0xBACA6891, void *, sceKernelGetThreadTLSAddr, SceUID thid, int key)
{
    VitaThreadInfo *ti = get_thread_info_for_uid(thid);

    if (!ti)
        return NULL;

    if (key >= 0 && key <= 0x100)
        return &ti->vita_tls[key];

    return NULL;
}

/* SceLibKernel declared in SceLibKernel.c */
DECLARE_LIBRARY(SceThreadmgr, 0x859a24b1);
DECLARE_LIBRARY(SceThreadmgrCoredumpTime, 0x5E8D0E22);

int SceKernelThreadMgr_init(const GuestTlsTemplate *main_tls, bool retarget_thread_pointer)
{
    thread_events_init();
    g_main_tls = main_tls ? *main_tls : (GuestTlsTemplate){0};
    if (!guest_tls_template_valid(&g_main_tls)) return SCE_KERNEL_ERROR_ILLEGAL_ADDR;
    g_retarget_thread_pointer=retarget_thread_pointer;
    g_vita_thread_info_tls_slot_id = threadTlsAlloc(NULL);
    vita_thread_info_dict_init(g_vita_thread_infos);
    rwlockInit(&g_vita_thread_infos_lock);
    g_thread_shutdown=false;

    return 0;
}

int SceKernelThreadMgr_quiesce(void)
{
    rwlockWriteLock(&g_vita_thread_infos_lock);
    g_thread_shutdown=true;
    int result=0;
    vita_thread_info_dict_it_t it;
    for(vita_thread_info_dict_it(it,g_vita_thread_infos);
        !vita_thread_info_dict_end_p(it);vita_thread_info_dict_next(it)) {
        VitaThreadInfo *thread=vita_thread_info_dict_ref(it)->value;
        if(atomic_load(&thread->started) &&
           (!atomic_load(&thread->completed) ||
            R_FAILED(waitSingle(waiterForThread(&thread->thread),0)))) {
            result=SCE_KERNEL_ERROR_NOT_DORMANT;
            break;
        }
    }
    rwlockWriteUnlock(&g_vita_thread_infos_lock);
    return result;
}

int SceKernelThreadMgr_finish(void)
{
    int result=SceKernelThreadMgr_quiesce();
    if(result)return result;
    thread_events_finish();
    g_main_tls = (GuestTlsTemplate){0};
    g_retarget_thread_pointer=false;
    threadTlsFree(g_vita_thread_info_tls_slot_id);
    vita_thread_info_dict_clear(g_vita_thread_infos);

    return 0;
}

VitaThreadInfo *SceKernelThreadMgr_get_thread_info(void)
{
    return threadTlsGet(g_vita_thread_info_tls_slot_id);
}

EXPORT(SceThreadmgr,0xD4C367B2,int,sceKernelSendSignal,SceUID uid)
{
    /* Keep the UID record alive until both the pending bit and native event
     * are published; a raw pointer returned after unlocking is insufficient. */
    rwlockReadLock(&g_vita_thread_infos_lock);
    VitaThreadInfo **entry=vita_thread_info_dict_get(g_vita_thread_infos,uid);
    int result=SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    if(entry) {
        VitaThreadInfo *thread=*entry;
        if(atomic_exchange(&thread->signal_pending,true)) result=SCE_KERNEL_ERROR_ALREADY_SENT;
        else {ueventSignal(&thread->signal_event);result=0;}
    }
    rwlockReadUnlock(&g_vita_thread_infos_lock);
    return result;
}
EXPORT(SceLibKernel,0xADCA94E5,int,sceKernelWaitSignal,SceUInt32 unknown,SceUInt32 delay,
       SceUInt32 *timeout)
{
    if(unknown) return SCE_KERNEL_ERROR_INVALID_ARGUMENT;
    VitaThreadInfo *thread=SceKernelThreadMgr_get_thread_info();
    if(!thread) return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    uint64_t start=armGetSystemTick(),duration=timeout ? (uint64_t)*timeout*1000 : UINT64_MAX;
    /* A queued signal bypasses the optional pre-wait delay. As with DelayThread,
     * delay is interpreted in microseconds; it consumes the original deadline. */
    if(delay && !atomic_load(&thread->signal_pending)) svcSleepThread((s64)delay*1000);
    uint64_t elapsed=armTicksToNs(armGetSystemTick()-start);
    uint64_t remaining=timeout ? (elapsed>=duration ? 0 : duration-elapsed) : UINT64_MAX;
    Result result=waitSingle(waiterForUEvent(&thread->signal_event),remaining);
    if(!R_FAILED(result)) atomic_store(&thread->signal_pending,false);
    if(timeout) {
        elapsed=armTicksToNs(armGetSystemTick()-start);
        *timeout=elapsed>=duration ? 0 : (SceUInt32)((duration-elapsed)/1000);
    }
    if(result==0xEA01) return SCE_KERNEL_ERROR_WAIT_TIMEOUT;
    return R_FAILED(result) ? (int)SCE_KERNEL_ERROR_THREAD_ERROR : 0;
}
EXPORT(SceThreadmgr,0x50407BF4,int,_sceKernelWaitSignal,SceUInt32 unknown,SceUInt32 delay,
       SceUInt32 *timeout)
{ return sceKernelWaitSignal(unknown,delay,timeout); }

EXPORT(SceThreadmgr,0xF1AE5654,int,sceKernelGetThreadCpuAffinityMask,SceUID uid)
{
    if(!uid) {
        VitaThreadInfo *caller=SceKernelThreadMgr_get_thread_info();
        if(!caller)return SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
        uid=caller->uid;
    }
    rwlockReadLock(&g_vita_thread_infos_lock);
    VitaThreadInfo **entry=vita_thread_info_dict_get(g_vita_thread_infos,uid);
    int result=entry ? ((*entry)->affinity_mask ? (*entry)->affinity_mask : SCE_KERNEL_CPU_MASK_USER_ALL)
                     : (int)SCE_KERNEL_ERROR_UNKNOWN_THREAD_ID;
    rwlockReadUnlock(&g_vita_thread_infos_lock);
    return result;
}
EXPORT(SceThreadmgr,0x212E6C35,int,_sceKernelGetThreadCpuAffinityMask,SceUID uid)
{ return sceKernelGetThreadCpuAffinityMask(uid); }
