#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <uam/compiler_iface.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <unistd.h>
#ifndef __SWITCH__
#include <mutex>
#endif

#include "uam_compiler_iface_c.h"
#include "config.h"
#include "native_fpscr.h"
#include "uam_dksh.h"
#include "uam_memory_writer.h"
#ifndef UAM_DISABLE_DISK_CACHE
#include "uam_shader_cache.h"
#ifndef UAM_CACHE_DIRECTORY
#define UAM_CACHE_DIRECTORY VITA2HOS_ROOT_PATH "/shader-cache"
#endif
#ifndef UAM_CACHE_REVISION
#error "The shader cache requires a build-derived backend revision"
#endif
#endif
#ifdef __SWITCH__
#include "log.h"
#endif

#ifndef UAM_CAPTURE_PREFIX
#define UAM_CAPTURE_PREFIX VITA2HOS_ROOT_PATH "/uam-pending"
#endif

namespace {
/* UAM owns process-global GLSL context/type caches. Its destructor releases
 * those caches, so the protected lifetime must include construction/destruction. */
#ifdef __SWITCH__
Mutex compiler_lock;
struct CompilerGuard {
    CompilerGuard() { mutexLock(&compiler_lock); }
    ~CompilerGuard() { mutexUnlock(&compiler_lock); }
};
#else
std::mutex compiler_lock;
using CompilerGuard = std::lock_guard<std::mutex>;
#endif

/* Opt-in, bounded crash evidence. Only the input currently being compiled is
 * retained; successful compilation removes it. No shader corpus is accumulated. */
bool capture_input(pipeline_stage stage, const char *source)
{
    FILE *enabled = fopen(UAM_CAPTURE_PREFIX ".enabled", "rb");
    if (!enabled) return false;
    fclose(enabled);
    /* A failed/oversized capture must never leave an older input looking like
     * evidence for the next compile. */
    unlink(UAM_CAPTURE_PREFIX ".glsl");
    unlink(UAM_CAPTURE_PREFIX ".txt");
    const size_t limit = 2 * 1024 * 1024;
    size_t length = strnlen(source, limit + 1);
    if (length > limit) return false;
    unsigned long long hash = 14695981039346656037ULL;
    for (size_t i = 0; i < length; ++i) {
        hash ^= (unsigned char)source[i];
        hash *= 1099511628211ULL;
    }
    FILE *file = fopen(UAM_CAPTURE_PREFIX ".glsl.tmp", "wb");
    if (!file) return false;
    bool ok = fwrite(source, 1, length, file) == length;
    if (fclose(file) != 0) ok = false;
    if (!ok || rename(UAM_CAPTURE_PREFIX ".glsl.tmp", UAM_CAPTURE_PREFIX ".glsl") != 0) {
        unlink(UAM_CAPTURE_PREFIX ".glsl.tmp");
        return false;
    }
    file = fopen(UAM_CAPTURE_PREFIX ".txt", "wb");
    if (!file) {
        unlink(UAM_CAPTURE_PREFIX ".glsl");
        return false;
    }
    ok = fprintf(file, "stage=%d\nbytes=%zu\nfnv1a64=%016llx\n", (int)stage, length, hash) > 0;
    if (fclose(file) != 0) ok = false;
    if (!ok) {
        unlink(UAM_CAPTURE_PREFIX ".glsl");
        unlink(UAM_CAPTURE_PREFIX ".txt");
    }
#ifdef __SWITCH__
    uint64_t tid = 0;
    svcGetThreadId(&tid, CUR_THREAD_HANDLE);
    LOG("UAM_CAPTURE stage=%d bytes=%zu fnv1a64=%016llx tid=%" PRIu64 " saved=%u",
        (int)stage, length, hash, tid, (unsigned)ok);
#endif
    return ok;
}
}

extern "C" {

static bool compile_alloc(pipeline_stage stage, const char *glsl_source, void **buffer,
                           uint32_t capacity, uint32_t *size)
{
    if (buffer)
        *buffer = nullptr;
    if (size)
        *size = 0;
    if (!glsl_source || !buffer || !size || !capacity)
        return false;
#ifdef __SWITCH__
    uint64_t entered=armGetSystemTick(),flag_ticks=0,lookup_ticks=0;
    uint32_t entry_fpscr=v2h_native_fpscr();
    CompilerGuard guard;
    uint64_t lock_ticks=armGetSystemTick()-entered;
#else
    CompilerGuard guard(compiler_lock);
#endif
#ifndef UAM_DISABLE_DISK_CACHE
    /* Explicit compiler-input diagnostics must execute the compiler even when
     * this input is already cached, so their timing/evidence stays meaningful.
     * Sample once per call, rather than opening an absent flag again after a
     * cache miss. A subsequent call still observes a newly created flag. */
#ifdef __SWITCH__
    uint64_t flag_start=armGetSystemTick();
#endif
    const bool capture_requested=access(UAM_CAPTURE_PREFIX ".enabled",F_OK)==0;
#ifdef __SWITCH__
    flag_ticks=armGetSystemTick()-flag_start;
#endif
    if (!capture_requested) {
#ifdef __SWITCH__
        uint64_t cache_start=armGetSystemTick();
#endif
        bool hit=uam_cache_load(UAM_CACHE_DIRECTORY,UAM_CACHE_REVISION,(uint32_t)stage,
                                glsl_source,capacity,buffer,size);
#ifdef __SWITCH__
        lookup_ticks=armGetSystemTick()-cache_start;
#endif
        if (hit) {
#ifdef __SWITCH__
            LOG("UAM_CACHE_HIT stage=%d bytes=%u load_us=%" PRIu64 " lock_us=%" PRIu64 " flag_us=%" PRIu64,
                (int)stage,*size,armTicksToNs(lookup_ticks)/1000,
                armTicksToNs(lock_ticks)/1000,armTicksToNs(flag_ticks)/1000);
#endif
            return true;
        }
    }
#else
    const bool capture_requested=true;
#endif
#ifdef __SWITCH__
    uint64_t capture_start=armGetSystemTick();
#endif
    struct CaptureCleanup {
        bool captured, success = false;
        ~CaptureCleanup() {
            if (captured && success) {
                unlink(UAM_CAPTURE_PREFIX ".glsl");
                unlink(UAM_CAPTURE_PREFIX ".txt");
            }
        }
    } capture{capture_requested && capture_input(stage, glsl_source)};
#ifdef __SWITCH__
    uint64_t capture_ticks=armGetSystemTick()-capture_start;
    LOG("UAM_COMPILE_ENTER stage=%d captured=%u", (int)stage, (unsigned)capture.captured);
#endif
#ifdef __SWITCH__
    /* Destroyed after the compiler: output_cleanup includes bounded memory
     * emission, cache persistence and compiler teardown. Both phases
     * are wall times and can include preemption by other guest threads. */
    struct PhaseTiming {
        uint64_t start = armGetSystemTick(), compiled = 0, submit_ticks = 0;
        uint64_t entered,lock_ticks,flag_ticks,lookup_ticks,capture_ticks;
        uint32_t fpscr;
        bool success = false;
        ~PhaseTiming() {
            if (success)
                LOG("UAM_PHASE_TIMING compile_us=%" PRIu64 " output_cleanup_us=%" PRIu64
                    " lock_us=%" PRIu64 " flag_us=%" PRIu64 " lookup_us=%" PRIu64
                    " capture_us=%" PRIu64 " submit_us=%" PRIu64 " total_us=%" PRIu64 " fpscr=%08" PRIx32,
                    armTicksToNs(compiled - start) / 1000,
                    armTicksToNs(armGetSystemTick() - compiled) / 1000,
                    armTicksToNs(lock_ticks)/1000,armTicksToNs(flag_ticks)/1000,
                    armTicksToNs(lookup_ticks)/1000,armTicksToNs(capture_ticks)/1000,
                    armTicksToNs(submit_ticks)/1000,armTicksToNs(armGetSystemTick()-entered)/1000,fpscr);
        }
    } timing;
    timing.entered=entered;timing.lock_ticks=lock_ticks;timing.flag_ticks=flag_ticks;
    timing.lookup_ticks=lookup_ticks;timing.capture_ticks=capture_ticks;
    timing.fpscr=entry_fpscr;
#endif
    /* The build links UAM with preserved indirect metadata in IR clones,
     * allowing its normal optimization level without the SSBO emitLDG fault. */
    DekoCompiler compiler{ stage, 3 };
    bool rc = compiler.CompileGlsl(glsl_source);
    if (!rc)
        return false;
#ifdef __SWITCH__
    timing.compiled = armGetSystemTick();
#endif

    /* Query validated 32-bit sizes before allocating or writing. The SDK's
     * original unbounded memory API is deliberately not used. */
    uint32_t length = 0, emitted = 0;
    if (!v2h_uam_output(compiler,nullptr,0,&length) || length < 24 ||
        length > capacity || length > 8U * 1024U * 1024U)
        return false;
    std::unique_ptr<void, decltype(&free)> data(malloc(length), free);
    if (!data || !v2h_uam_output(compiler,data.get(),length,&emitted) || emitted != length)
        return false;
    if (!uam_dksh_valid(data.get(),length))
        return false;
    *buffer = data.release();
    *size = length;
#ifndef UAM_DISABLE_DISK_CACHE
#ifdef __SWITCH__
    uint64_t submit_start=armGetSystemTick();
#endif
    uam_cache_store(UAM_CACHE_DIRECTORY,UAM_CACHE_REVISION,(uint32_t)stage,
                    glsl_source,*buffer,*size);
#ifdef __SWITCH__
    timing.submit_ticks=armGetSystemTick()-submit_start;
#endif
#endif
    capture.success = true;
#ifdef __SWITCH__
    timing.success = true;
#endif
    return true;
}

bool uam_compiler_compile_glsl_alloc(pipeline_stage stage, const char *glsl_source,
                                     void **buffer, uint32_t *size)
{
    return compile_alloc(stage, glsl_source, buffer, UINT32_MAX, size);
}

bool uam_compiler_compile_glsl(pipeline_stage stage, const char *glsl_source, void *buffer,
                               uint32_t capacity, uint32_t *size)
{
    if (size) *size = 0;
    if (!buffer || !size) return false;
    void *compiled = nullptr;
    if (!compile_alloc(stage, glsl_source, &compiled, capacity, size)) return false;
    memcpy(buffer, compiled, *size);
    free(compiled);
    return true;
}
}
