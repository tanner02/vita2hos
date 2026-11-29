#ifndef SCE_KERNEL_THREAD_MGR_H
#define SCE_KERNEL_THREAD_MGR_H

#include <psp2/kernel/threadmgr.h>
#include <stdatomic.h>
#include "guest_tls.h"
#include "load_process_params.h"
#include "thread_events.h"
#include "native_thread_context.h"

typedef struct {
    uint32_t index;
    Thread thread;
    SceUID uid;
    char name[32];
    SceKernelThreadEntry entry;
    SceSize arglen;
    void *argp;
    atomic_int return_status;
    int initial_priority;
    int affinity_mask; /* Raw guest mask; native scheduling uses its user-core bits. */
    atomic_int priority; /* Resolved Vita priority, before mapping to Horizon. */
    uint32_t *vita_tls;
    void *vita_user_tls;
    atomic_bool started, completed;
    bool exit_notified;
    UEvent signal_event;
    atomic_bool signal_pending;
    VitaThreadEventFrame *event_frames;
} VitaThreadInfo;

/* The immutable template is borrowed until all guest threads have stopped. */
int SceKernelThreadMgr_init(const GuestTlsTemplate *main_tls, bool retarget_thread_pointer);
/* Freeze creation/start and prove native worker termination before teardown.
 * Failure leaves TLS, metadata and callback registrations intact. */
int SceKernelThreadMgr_quiesce(void);
int SceKernelThreadMgr_finish(void);
/* Called on the current guest thread immediately before its nonreturning exit. */
void SceKernelThreadMgr_prepare_current_exit(int status);
VitaThreadInfo *SceKernelThreadMgr_get_thread_info(void);
int SceKernelThreadMgr_probe_context(uint32_t uid,NativeThreadSample *out);
/* Runs one dependency start on a fresh guest thread, joins it, and returns its
 * return/explicit-exit status. Inherits the calling guest thread's priority.
 * Once started, a failed host wait is retried: live guest mappings cannot be
 * released until termination has been established. */
int SceKernelThreadMgr_run_module_start(SceKernelThreadEntry entry);
int SceKernelThreadMgr_main_entry(SceKernelThreadEntry entry, int args, void *argp);
int SceKernelThreadMgr_main_entry_configured(SceKernelThreadEntry entry, int args, void *argp,
                                             const LoadProcessParameters *parameters);

#endif
