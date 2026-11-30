#ifndef GXM_COMPILED_CACHE_H
#define GXM_COMPILED_CACHE_H
#include <stdbool.h>
#include <stdint.h>
#include "uam_shader_cache.h"

/* Separate cache ownership/budget from the GLSL compiler cache. Serialized
 * internally; failures are misses. Exact identity and revision, source bytes,
 * payload digest and DKSH layout are checked before returning owned storage. */
bool gxm_compiled_cache_load(const char *revision,uint32_t stage,const char *identity,
    void **output,uint32_t *size);
void gxm_compiled_cache_store(const char *revision,uint32_t stage,const char *identity,
    const void *data,uint32_t size);
void gxm_compiled_cache_store_progress(UamCacheStoreProgress *progress);
#endif
