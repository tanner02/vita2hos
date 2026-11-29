#ifndef TEST_CODEC_MEMORY_HOST_H
#define TEST_CODEC_MEMORY_HOST_H
#ifndef TEST_THREADED_RWLOCK
#define TEST_THREADED_RWLOCK
#endif
#include "../../source/modules/SceSysmem.c"
#include "../../source/codec_pool.c"
#include "../../source/modules/SceCodecEngine.c"
static atomic_uint codec_test_mappings;
DkMemBlock dk_map_memblock(DkDevice device,void *address,uint32_t size,uint32_t flags)
{
    (void)device;(void)address;(void)size;(void)flags;
    void *p=malloc(1);if(p)atomic_fetch_add(&codec_test_mappings,1);return p;
}
void dkMemBlockDestroy(DkMemBlock p)
{assert(p && atomic_fetch_sub(&codec_test_mappings,1));free(p);}
#endif
