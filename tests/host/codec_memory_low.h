#ifndef TEST_CODEC_MEMORY_LOW_H
#define TEST_CODEC_MEMORY_LOW_H
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#ifndef MAP_32BIT
#define MAP_32BIT 0
#endif
/* Host-only address placement for APIs whose external VA remains 32 bits.
 * Runtime Sysmem, pools and lease accounting below are the real providers. */
static struct {void *raw,*base;size_t bytes;} low_mapping;
static void *low_aligned_alloc(size_t alignment,size_t bytes)
{
    assert(!low_mapping.raw && alignment && !(alignment&(alignment-1)));
    size_t total=bytes+alignment;
    void *raw=mmap(NULL,total,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_32BIT,-1,0);
    if(raw==MAP_FAILED)return NULL;
    uintptr_t base=((uintptr_t)raw+alignment-1)&~(uintptr_t)(alignment-1);
    assert(base+bytes<=UINT32_MAX);
    low_mapping.raw=raw;low_mapping.base=(void *)base;low_mapping.bytes=total;return (void *)base;
}
static void low_free(void *p)
{
    if(p && p==low_mapping.base) {
        assert(!munmap(low_mapping.raw,low_mapping.bytes));memset(&low_mapping,0,sizeof(low_mapping));
    } else free(p);
}
#define aligned_alloc low_aligned_alloc
#define free low_free
#include "codec_memory_host.h"
#undef free
#undef aligned_alloc
#endif
