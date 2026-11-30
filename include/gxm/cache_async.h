#ifndef GXM_CACHE_ASYNC_H
#define GXM_CACHE_ASYNC_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Start before guest callers; finish after they quiesce. New writes normally
 * wait for 250 ms without foreground translation/cache activity and no scopes
 * in progress. To bound deferral during continuous activity, a write may be
 * selected once the oldest queued job is 2 s old, with at least 250 ms after the
 * prior forced write completes. An already active write is not preempted.
 * Optional writes may be dropped on allocation/startup failure, capacity
 * pressure or shutdown.
 * The native writer starts at the default CPU and priority 59. It may be
 * assigned the full process-permitted mask for user cores 0..2, preferring the
 * highest eligible core and allowing migration within that mask. Query or
 * setter failures leave the default CPU configuration in place.
 * Finish waits at most one second for an active writer; -1 requires native
 * process exit without tearing down filesystem or worker-owned resources. */
int v2h_gxp_cache_start(void);
int v2h_gxp_cache_finish(void);
void v2h_gxp_cache_store(const char *,uint32_t,const char *,const void *,uint32_t);
bool v2h_gxp_cache_load(const char *,uint32_t,const char *,void **,uint32_t *);
/* Native compiler storage adapter. Shares the same writer and quotas; keys
 * include cache kind and directory. The compiler wrapper owns diagnostic bypass.
 * Like the disk reader, loads return independently owned free()-able storage. */
void v2h_uam_cache_store(const char *,const char *,uint32_t,const char *,const void *,uint32_t);
bool v2h_uam_cache_load(const char *,const char *,uint32_t,const char *,uint32_t,void **,uint32_t *);
/* Balanced native-only scopes may nest, including the load/store wrappers.
 * Hold across the whole translation, not just individual cache calls. */
void v2h_gxp_cache_foreground_begin(void);
void v2h_gxp_cache_foreground_end(void);
typedef struct {
    /* One-time writer-start snapshot; zero/unavailable until sampled. Results
     * indicate query success independently of the returned values. set_result
     * is the optional setter result (zero also means skipped/no change, not
     * proof that affinity changed); the queried effective mask is authoritative. */
    bool sampled;
    uint32_t current;
    int32_t preferred;
    uint64_t affinity,allowed;
    uint32_t affinity_result,allowed_result,set_result;
} V2hGxpCacheCpu;
typedef struct {
    uint64_t enqueued,completed,discarded,deduplicated,pending_hits,disk_reads;
    uint64_t bytes,peak_bytes,jobs;
    uint32_t start_result;
    uint32_t wait_result;
    uint32_t foreground_calls;
    uint64_t quiet_ns;
    /* Backend-call wall time excludes queue-lock wait; total saturates at
     * UINT64_MAX. Maximum is one call. Forced attempts count completed backend
     * calls selected by the forced path, not confirmed durable writes. */
    uint64_t backend_write_ns,backend_write_max_ns,forced_attempts;
    V2hGxpCacheCpu writer_cpu;
    bool active,accepting;
} V2hGxpCacheStats;
/* Completed counts writer attempts, not successful durable file writes. */
void v2h_gxp_cache_stats(V2hGxpCacheStats *);
/* Never wait for a guest-owned lock; false leaves output unchanged. */
bool v2h_gxp_cache_try_stats(V2hGxpCacheStats *);
#ifdef __cplusplus
}
#endif
#endif
