#include <switch.h>
#include "config.h"
#include "gxm/compiled_cache.h"

#ifndef GXM_COMPILED_CACHE_DIRECTORY
#define GXM_COMPILED_CACHE_DIRECTORY VITA2HOS_ROOT_PATH "/gxp-cache"
#endif
#ifndef GXM_COMPILED_CACHE_BYPASS
#define GXM_COMPILED_CACHE_BYPASS VITA2HOS_ROOT_PATH "/uam-pending.enabled"
#endif

/* Instantiate the existing exact-input/integrity/atomic-write implementation
 * with independent symbols and static budget. Keep the compiler implementation
 * unchanged so its existing backend revision and warm GLSL cache stay valid. */
#define uam_cache_load gxm_cache_load_owned
#define uam_cache_store gxm_cache_store_owned
#include "uam_shader_cache.c"
#undef uam_cache_load
#undef uam_cache_store

static Mutex cache_lock;
bool gxm_compiled_cache_load(const char *revision,uint32_t stage,const char *identity,
    void **output,uint32_t *size)
{
    if(output)*output=NULL;
    if(size)*size=0;
    mutexLock(&cache_lock);
    bool result=access(GXM_COMPILED_CACHE_BYPASS,F_OK)!=0 &&
        gxm_cache_load_owned(GXM_COMPILED_CACHE_DIRECTORY,revision,stage,identity,
            UINT32_MAX,output,size);
    mutexUnlock(&cache_lock);return result;
}
void gxm_compiled_cache_store(const char *revision,uint32_t stage,const char *identity,
    const void *data,uint32_t size)
{
    mutexLock(&cache_lock);
    if(access(GXM_COMPILED_CACHE_BYPASS,F_OK)!=0)
        gxm_cache_store_owned(GXM_COMPILED_CACHE_DIRECTORY,revision,stage,identity,data,size);
    mutexUnlock(&cache_lock);
}
