#ifndef VITA2HOS_UAM_SHADER_CACHE_H
#define VITA2HOS_UAM_SHADER_CACHE_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Stores must be serialized. Loads may run alongside atomic replacement and
 * return independently owned,
 * free()-able storage only after source, revision, integrity and DKSH checks.
 * All cache errors are misses; callers may always compile normally instead. */
bool uam_cache_load(const char *directory,const char *revision,uint32_t stage,
    const char *source,uint32_t capacity,void **data,uint32_t *size);
void uam_cache_store(const char *directory,const char *revision,uint32_t stage,
    const char *source,const void *data,uint32_t size);

/* Lock-free, best-effort snapshot of the most recent store progress. The four
 * fields are independent atomic reads and do not form a coherent snapshot. */
typedef enum UamCacheStorePhase {
    UAM_CACHE_STORE_IDLE = 0,
    UAM_CACHE_STORE_VALIDATE,
    UAM_CACHE_STORE_MKDIR,
    UAM_CACHE_STORE_SCAN_OPEN,
    UAM_CACHE_STORE_SCAN_READ,
    UAM_CACHE_STORE_SCAN_STAT,
    UAM_CACHE_STORE_SCAN_CLOSE,
    UAM_CACHE_STORE_TEMP_OPEN,
    UAM_CACHE_STORE_WRITE,
    UAM_CACHE_STORE_CLOSE,
    UAM_CACHE_STORE_RENAME,
    UAM_CACHE_STORE_DONE,
    UAM_CACHE_STORE_FAILED
} UamCacheStorePhase;

/* Error values with the high bit set are logical rejections; other nonzero
 * values are errno values. */
typedef enum UamCacheStoreError {
    UAM_CACHE_STORE_ERROR_NONE = 0,
    UAM_CACHE_STORE_ERROR_INVALID_DATA = UINT32_C(0x80000001),
    UAM_CACHE_STORE_ERROR_INVALID_KEY = UINT32_C(0x80000002),
    UAM_CACHE_STORE_ERROR_BUDGET = UINT32_C(0x80000003),
    UAM_CACHE_STORE_ERROR_PATH = UINT32_C(0x80000004),
    UAM_CACHE_STORE_ERROR_WRITE = UINT32_C(0x80000005),
    UAM_CACHE_STORE_ERROR_CLOSE = UINT32_C(0x80000006),
    UAM_CACHE_STORE_ERROR_RENAME = UINT32_C(0x80000007)
} UamCacheStoreError;

typedef struct UamCacheStoreProgress {
    uint32_t phase;
    uint32_t scan_entries;
    uint32_t owned_entries;
    uint32_t error;
} UamCacheStoreProgress;

void uam_cache_store_progress_get(UamCacheStoreProgress *progress);
#ifdef __cplusplus
}
#endif
#endif
