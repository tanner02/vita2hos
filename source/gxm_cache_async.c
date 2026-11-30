#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <switch.h>
#ifdef __SWITCH__
#include <inttypes.h>
#include "log.h"
extern Result v2h_native_get_thread_core_mask(s32 *,u64 *,Handle);
#endif
#if defined(__SWITCH__) || defined(V2H_CACHE_NATIVE_AFFINITY_TEST)
extern Result v2h_native_set_thread_core_mask(Handle,s32,u64);
#endif
#include "config.h"
#include "gxm/cache_async.h"
#include "gxm/compiled_cache.h"
#include "uam_dksh.h"
#include "uam_shader_cache.h"
#include "vita_sha1.h"

#ifndef GXM_COMPILED_CACHE_DIRECTORY
#define GXM_COMPILED_CACHE_DIRECTORY VITA2HOS_ROOT_PATH "/gxp-cache"
#endif
#ifndef GXM_COMPILED_CACHE_BYPASS
#define GXM_COMPILED_CACHE_BYPASS VITA2HOS_ROOT_PATH "/uam-pending.enabled"
#endif
#ifndef GXM_ASYNC_MAX_BYTES
#define GXM_ASYNC_MAX_BYTES (32U*1024U*1024U)
#endif
#ifndef GXM_ASYNC_MAX_JOBS
#define GXM_ASYNC_MAX_JOBS 4096U
#endif
#define ASYNC_SOURCE_LIMIT (2U*1024U*1024U)
#define ASYNC_BINARY_LIMIT (8U*1024U*1024U)
#define ASYNC_DIRECTORY_LIMIT 768U
#define ASYNC_QUIET_NS UINT64_C(250000000)
#define ASYNC_FORCE_AGE_NS UINT64_C(2000000000)
#define ASYNC_FORCE_COOLDOWN_NS UINT64_C(250000000)
typedef enum { CACHE_GXP, CACHE_UAM } CacheKind;

/* This existing reader has no shared mutable budget/state. Atomic replacement
 * permits concurrent reads; a replacement/unlink race is a validated miss. */
extern bool gxm_cache_load_owned(const char *,const char *,uint32_t,const char *,
                                uint32_t,void **,uint32_t *);
typedef struct CacheJob {
    struct CacheJob *next;
    size_t cost;
    uint32_t stage,size;
    uint64_t accepted_tick;
    CacheKind kind;
    unsigned char digest[20];
    const char *directory,*revision,*identity;
    const void *data;
    unsigned char storage[];
} CacheJob;
static Mutex queue_lock;
static CondVar changed;
static Thread writer;
static bool attempted,created,started,stopping,accepting;
static CacheJob *head,*tail,*active;
static V2hGxpCacheStats stats;
/* Cache API activity brackets all caller-side file checks/reads, not only the
 * copy into the queue. Prefer avoiding writes during a shader burst; the age
 * deadline below permits occasional progress during sustained activity. An
 * already active atomic write still runs to completion. */
static unsigned foreground_calls;
static uint64_t last_foreground_tick;
static bool forced_write_completed;
static uint64_t last_forced_completion_tick;

void v2h_gxp_cache_foreground_begin(void)
{
    mutexLock(&queue_lock);++foreground_calls;mutexUnlock(&queue_lock);
}
void v2h_gxp_cache_foreground_end(void)
{
    mutexLock(&queue_lock);--foreground_calls;
    last_foreground_tick=armGetSystemTick();
    condvarWakeAll(&changed);mutexUnlock(&queue_lock);
}

static bool async_key(const char *revision,const char *identity,size_t *rlen,size_t *ilen,
                      unsigned char hash[20])
{
    if(!revision || !identity)return false;
    *rlen=strnlen(revision,129);*ilen=strnlen(identity,ASYNC_SOURCE_LIMIT+1U);
    if(!*rlen || *rlen>128 || *ilen>ASYNC_SOURCE_LIMIT)return false;
    VitaSha1 sha;vita_sha1_init(&sha);vita_sha1_update(&sha,identity,*ilen);
    vita_sha1_finish(&sha,hash);return true;
}
static bool matches(const CacheJob *job,CacheKind kind,const char *directory,const char *revision,uint32_t stage,
                    const char *identity,const unsigned char hash[20])
{
    return job && job->kind==kind && !strcmp(job->directory,directory) &&
        job->stage==stage && !memcmp(job->digest,hash,20) &&
        !strcmp(job->revision,revision) && !strcmp(job->identity,identity);
}
/* Called with queue_lock held. The newest accepted value wins even when an
 * older in-flight entry happens to contain the same bytes as a new request. */
static CacheJob *pending_match(CacheKind kind,const char *directory,const char *revision,uint32_t stage,const char *identity,
                              const unsigned char hash[20])
{
    CacheJob *found=matches(active,kind,directory,revision,stage,identity,hash)?active:NULL;
    for(CacheJob *job=head;job;job=job->next)
        if(matches(job,kind,directory,revision,stage,identity,hash))found=job;
    return found;
}
static void discard_queued(void)
{
    while(head) {
        CacheJob *job=head;head=job->next;
        stats.bytes-=job->cost;--stats.jobs;++stats.discarded;free(job);
    }
    tail=NULL;
}
/* Called with queue_lock held. Queue order is acceptance order, so only the
 * oldest queued job controls the bounded deferral deadline. */
static uint64_t forced_wait_ns(uint64_t now)
{
    if(!head)return UINT64_MAX;
    uint64_t age=armTicksToNs(now-head->accepted_tick);
    uint64_t wait=age>=ASYNC_FORCE_AGE_NS?0:ASYNC_FORCE_AGE_NS-age;
    if(forced_write_completed) {
        uint64_t since_completion=armTicksToNs(now-last_forced_completion_tick);
        uint64_t cooldown=since_completion>=ASYNC_FORCE_COOLDOWN_NS?0:
            ASYNC_FORCE_COOLDOWN_NS-since_completion;
        if(cooldown>wait)wait=cooldown;
    }
    return wait;
}
static uint64_t saturating_add(uint64_t a,uint64_t b)
{ return UINT64_MAX-a<b?UINT64_MAX:a+b; }
#if defined(__SWITCH__) || defined(V2H_CACHE_NATIVE_AFFINITY_TEST)
static Result configure_writer_affinity(Thread *thread)
{
    u64 allowed_mask=0;
    Result result=svcGetInfo(&allowed_mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0);
    if(R_FAILED(result))return result;
    u64 eligible=allowed_mask&UINT64_C(7);
    if(!eligible)return 0;
    s32 preferred=0;
    for(s32 core=0;core<3;++core)if(eligible&(UINT64_C(1)<<core))preferred=core;
    return v2h_native_set_thread_core_mask(thread->handle,preferred,eligible);
}
#endif
static void write_main(void *unused)
{
    (void)unused;
#ifdef __SWITCH__
    s32 preferred_core=-1;u64 affinity_mask=0,allowed_core_mask=0;
    Result affinity_result=v2h_native_get_thread_core_mask(&preferred_core,&affinity_mask,threadGetCurHandle());
    Result allowed_result=svcGetInfo(&allowed_core_mask,InfoType_CoreMask,CUR_PROCESS_HANDLE,0);
    u32 current_core=svcGetCurrentProcessorNumber();
    V2hGxpCacheCpu cpu_snapshot={.sampled=true,.current=current_core,.preferred=preferred_core,
        .affinity=affinity_mask,.allowed=allowed_core_mask,
        .affinity_result=affinity_result,.allowed_result=allowed_result};
    LOG("GXP_CACHE_WRITER_CPU current=%" PRIu32
        " affinity_result=0x%08" PRIx32 " preferred=%" PRId32
        " affinity=0x%016" PRIx64 " allowed_result=0x%08" PRIx32
        " allowed=0x%016" PRIx64,
        current_core,affinity_result,preferred_core,affinity_mask,allowed_result,allowed_core_mask);
#endif
    mutexLock(&queue_lock);
#ifdef __SWITCH__
    cpu_snapshot.set_result=stats.writer_cpu.set_result;
    stats.writer_cpu=cpu_snapshot;
#endif
    for(;;) {
        while(!stopping) {
            uint64_t wait=UINT64_MAX;
            uint64_t now=armGetSystemTick();
            if(head) {
                uint64_t forced_wait=forced_wait_ns(now);
                if(forced_wait==0)break;
                wait=forced_wait;
                if(!foreground_calls) {
                    uint64_t quiet=armTicksToNs(now-last_foreground_tick);
                    if(quiet>=ASYNC_QUIET_NS)break;
                    uint64_t quiet_wait=ASYNC_QUIET_NS-quiet;
                    if(quiet_wait<wait)wait=quiet_wait;
                }
            }
            Result result=condvarWaitTimeout(&changed,&queue_lock,wait);
            bool timeout=wait!=UINT64_MAX && result==KERNELRESULT(TimedOut);
            if(R_FAILED(result) && !timeout) {
                stats.wait_result=result;
                accepting=false;stopping=true;discard_queued();break;
            }
        }
        if(stopping){mutexUnlock(&queue_lock);return;}
        CacheJob *job=head;head=job->next;if(!head)tail=NULL;
        bool forced=foreground_calls!=0 ||
            armTicksToNs(armGetSystemTick()-last_foreground_tick)<ASYNC_QUIET_NS;
        job->next=NULL;active=job;mutexUnlock(&queue_lock);
        uint64_t write_start=armGetSystemTick();
        if(job->kind==CACHE_UAM)
            uam_cache_store(job->directory,job->revision,job->stage,job->identity,job->data,job->size);
        else
            gxm_compiled_cache_store(job->revision,job->stage,job->identity,job->data,job->size);
        uint64_t write_end=armGetSystemTick();
        uint64_t write_ns=armTicksToNs(write_end-write_start);
        mutexLock(&queue_lock);
        active=NULL;stats.bytes-=job->cost;--stats.jobs;++stats.completed;
        stats.backend_write_ns=saturating_add(stats.backend_write_ns,write_ns);
        if(write_ns>stats.backend_write_max_ns)stats.backend_write_max_ns=write_ns;
        if(forced) {
            stats.forced_attempts=saturating_add(stats.forced_attempts,1);
            forced_write_completed=true;
            last_forced_completion_tick=write_end;
        }
        free(job);
    }
}
int v2h_gxp_cache_start(void)
{
    mutexLock(&queue_lock);
    if(attempted){int ret=accepting?0:-1;mutexUnlock(&queue_lock);return ret;}
    attempted=true;condvarInit(&changed);
    /* The runtime NPDM permits priorities 28..59. Keep this background writer
     * at the lowest permitted priority rather than outside that range. */
    Result result=threadCreate(&writer,write_main,NULL,NULL,0x10000,0x3b,-2);
    stats.start_result=result;
    if(R_FAILED(result)){mutexUnlock(&queue_lock);return -1;}
#if defined(__SWITCH__) || defined(V2H_CACHE_NATIVE_AFFINITY_TEST)
    stats.writer_cpu.set_result=configure_writer_affinity(&writer);
#endif
    created=true;result=threadStart(&writer);
    stats.start_result=result;
    if(R_FAILED(result)) {
        result=threadClose(&writer);if(!R_FAILED(result))created=false;
        mutexUnlock(&queue_lock);return -1;
    }
    started=true;accepting=true;mutexUnlock(&queue_lock);return 0;
}
int v2h_gxp_cache_finish(void)
{
    mutexLock(&queue_lock);
    attempted=true;accepting=false;stopping=true;discard_queued();
    if(!created){mutexUnlock(&queue_lock);return 0;}
    bool wait=started;if(wait)condvarWakeAll(&changed);
    mutexUnlock(&queue_lock);
    Result result=wait?waitSingle(waiterForThread(&writer),1000000000ULL):0;
    if(!R_FAILED(result))result=threadClose(&writer);
    if(R_FAILED(result))return -1;
    mutexLock(&queue_lock);created=false;started=false;mutexUnlock(&queue_lock);return 0;
}
static void store_foreground(CacheKind kind,const char *directory,const char *revision,uint32_t stage,const char *identity,
                        const void *data,uint32_t size)
{
    size_t rlen,ilen,dlen=directory?strnlen(directory,ASYNC_DIRECTORY_LIMIT):0;unsigned char hash[20];
    if(size>ASYNC_BINARY_LIMIT || !uam_dksh_valid(data,size) ||
       !async_key(revision,identity,&rlen,&ilen,hash) ||
       !dlen || dlen>=ASYNC_DIRECTORY_LIMIT ||
       (kind==CACHE_GXP && access(GXM_COMPILED_CACHE_BYPASS,F_OK)==0))return;
    size_t cost=sizeof(CacheJob)+dlen+1+rlen+1+ilen+1+size;
    mutexLock(&queue_lock);
    if(!accepting){++stats.discarded;mutexUnlock(&queue_lock);return;}
    CacheJob *newest=pending_match(kind,directory,revision,stage,identity,hash);
    bool duplicate=newest && newest->size==size && !memcmp(newest->data,data,size);
    if(duplicate){++stats.deduplicated;mutexUnlock(&queue_lock);return;}
    if(cost>GXM_ASYNC_MAX_BYTES || stats.bytes>GXM_ASYNC_MAX_BYTES-cost ||
       stats.jobs>=GXM_ASYNC_MAX_JOBS) {
        ++stats.discarded;mutexUnlock(&queue_lock);return;
    }
    CacheJob *job=malloc(cost);
    if(!job){++stats.discarded;mutexUnlock(&queue_lock);return;}
    *job=(CacheJob){.cost=cost,.stage=stage,.size=size,.kind=kind,.accepted_tick=armGetSystemTick()};memcpy(job->digest,hash,20);
    unsigned char *p=job->storage;
    job->directory=(const char *)p;memcpy(p,directory,dlen+1);p+=dlen+1;
    job->revision=(const char *)p;memcpy(p,revision,rlen+1);p+=rlen+1;
    job->identity=(const char *)p;memcpy(p,identity,ilen+1);p+=ilen+1;
    job->data=p;memcpy(p,data,size);
    if(tail)tail->next=job;else head=job;tail=job;
    stats.bytes+=cost;++stats.jobs;++stats.enqueued;
    if(stats.bytes>stats.peak_bytes)stats.peak_bytes=stats.bytes;
    condvarWakeAll(&changed);mutexUnlock(&queue_lock);
}
static bool load_disk(CacheKind kind,const char *directory,const char *revision,uint32_t stage,
                      const char *identity,uint32_t capacity,void **output,uint32_t *size)
{
    return kind==CACHE_UAM?uam_cache_load(directory,revision,stage,identity,capacity,output,size):
        gxm_cache_load_owned(directory,revision,stage,identity,capacity,output,size);
}
static bool load_foreground(CacheKind kind,const char *directory,const char *revision,uint32_t stage,const char *identity,
                       uint32_t capacity,
                       void **output,uint32_t *size)
{
    if(output)*output=NULL;
    if(size)*size=0;
    if(!output || !size || !directory || !*directory || strnlen(directory,ASYNC_DIRECTORY_LIMIT)>=ASYNC_DIRECTORY_LIMIT ||
       !capacity || !revision || !identity ||
       (kind==CACHE_GXP && access(GXM_COMPILED_CACHE_BYPASS,F_OK)==0))return false;
    /* Warm launches normally have no pending writes. Let the existing reader
     * validate/hash the input once rather than hashing it twice on that path. */
    mutexLock(&queue_lock);
    if(!active && !head) {
        ++stats.disk_reads;mutexUnlock(&queue_lock);
        return load_disk(kind,directory,revision,stage,identity,capacity,output,size);
    }
    mutexUnlock(&queue_lock);
    size_t rlen,ilen;unsigned char hash[20];
    if(!async_key(revision,identity,&rlen,&ilen,hash))return false;
    mutexLock(&queue_lock);
    CacheJob *found=pending_match(kind,directory,revision,stage,identity,hash);
    if(found) {
        if(found->size>capacity){mutexUnlock(&queue_lock);return false;}
        void *copy=malloc(found->size);
        if(copy){memcpy(copy,found->data,found->size);*output=copy;*size=found->size;++stats.pending_hits;}
        mutexUnlock(&queue_lock);return copy!=NULL;
    }
    ++stats.disk_reads;mutexUnlock(&queue_lock);
    return load_disk(kind,directory,revision,stage,identity,capacity,output,size);
}
void v2h_gxp_cache_store(const char *revision,uint32_t stage,const char *identity,
                        const void *data,uint32_t size)
{
    v2h_gxp_cache_foreground_begin();store_foreground(CACHE_GXP,GXM_COMPILED_CACHE_DIRECTORY,revision,stage,identity,data,size);
    v2h_gxp_cache_foreground_end();
}
bool v2h_gxp_cache_load(const char *revision,uint32_t stage,const char *identity,
                       void **output,uint32_t *size)
{
    v2h_gxp_cache_foreground_begin();bool result=load_foreground(CACHE_GXP,GXM_COMPILED_CACHE_DIRECTORY,revision,stage,identity,UINT32_MAX,output,size);
    v2h_gxp_cache_foreground_end();return result;
}
void v2h_uam_cache_store(const char *directory,const char *revision,uint32_t stage,
                       const char *source,const void *data,uint32_t size)
{
    v2h_gxp_cache_foreground_begin();store_foreground(CACHE_UAM,directory,revision,stage,source,data,size);
    v2h_gxp_cache_foreground_end();
}
bool v2h_uam_cache_load(const char *directory,const char *revision,uint32_t stage,
                      const char *source,uint32_t capacity,void **output,uint32_t *size)
{
    v2h_gxp_cache_foreground_begin();bool result=load_foreground(CACHE_UAM,directory,revision,stage,source,capacity,output,size);
    v2h_gxp_cache_foreground_end();return result;
}
static void snapshot_stats(V2hGxpCacheStats *output)
{
    *output=stats;output->active=active!=NULL;output->accepting=accepting;
    output->foreground_calls=foreground_calls;
    output->quiet_ns=armTicksToNs(armGetSystemTick()-last_foreground_tick);
}
void v2h_gxp_cache_stats(V2hGxpCacheStats *output)
{
    if(!output)return;
    mutexLock(&queue_lock);snapshot_stats(output);mutexUnlock(&queue_lock);
}
bool v2h_gxp_cache_try_stats(V2hGxpCacheStats *output)
{
    if(!output || !mutexTryLock(&queue_lock))return false;
    snapshot_stats(output);mutexUnlock(&queue_lock);return true;
}
