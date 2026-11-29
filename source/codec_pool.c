#include <limits.h>
#include <stddef.h>
#include <stdlib.h>
#include "codec_pool.h"

struct CodecPoolAllocation {
    CodecPoolAllocation *next;
    uint32_t offset,size,leases;
};
CodecPoolResult codec_pool_init(CodecPool *pool,void *base,uint32_t size)
{
    if(!pool || !base)return CODEC_POOL_INVALID_POINTER;
    if(pool->base || pool->allocations)return CODEC_POOL_BUSY;
    if((uintptr_t)base&255)return CODEC_POOL_INVALID_ALIGNMENT;
    if(!size || (size&255) || size>UINTPTR_MAX-(uintptr_t)base)return CODEC_POOL_INVALID_SIZE;
    pool->base=base;pool->size=size;return CODEC_POOL_OK;
}
void *codec_pool_alloc(CodecPool *pool,uint32_t size,uint32_t alignment)
{
    if(!pool || !pool->base || !size || size>UINT32_MAX-255)return NULL;
    if(alignment<256)alignment=256;
    if(alignment>(1U<<20) || (alignment&(alignment-1)))return NULL;
    size=(size+255)&~UINT32_C(255);
    uint32_t cursor=0;
    CodecPoolAllocation **slot=&pool->allocations;
    for(;;) {
        CodecPoolAllocation *next=*slot;
        uint32_t limit=next?next->offset:pool->size;
        uintptr_t address=(uintptr_t)pool->base+cursor;
        uint32_t padding=(uint32_t)(-address&(alignment-1));
        if(padding<=limit-cursor && size<=limit-cursor-padding) {
            CodecPoolAllocation *entry=malloc(sizeof(*entry));
            if(!entry)return NULL;
            *entry=(CodecPoolAllocation){.next=next,.offset=cursor+padding,.size=size};
            *slot=entry;return (unsigned char *)pool->base+entry->offset;
        }
        if(!next)return NULL;
        cursor=next->offset+next->size;slot=&next->next;
    }
}
CodecPoolResult codec_pool_free(CodecPool *pool,void *address)
{
    if(!pool || !pool->base || !address)return CODEC_POOL_INVALID_POINTER;
    uintptr_t value=(uintptr_t)address,base=(uintptr_t)pool->base;
    if(value<base || value-base>=pool->size)return CODEC_POOL_INVALID_POINTER;
    for(CodecPoolAllocation **slot=&pool->allocations;*slot;slot=&(*slot)->next) {
        CodecPoolAllocation *entry=*slot;
        if(value-base!=entry->offset)continue;
        if(entry->leases)return CODEC_POOL_BUSY;
        *slot=entry->next;free(entry);return CODEC_POOL_OK;
    }
    return CODEC_POOL_INVALID_POINTER;
}
CodecPoolResult codec_pool_destroy(CodecPool *pool)
{
    if(!pool)return CODEC_POOL_INVALID_POINTER;
    if(codec_pool_has_leases(pool))return CODEC_POOL_BUSY;
    while(pool->allocations) {
        CodecPoolAllocation *entry=pool->allocations;
        pool->allocations=entry->next;free(entry);
    }
    pool->base=NULL;pool->size=0;return CODEC_POOL_OK;
}
bool codec_pool_has_leases(const CodecPool *pool)
{
    if(pool)for(const CodecPoolAllocation *entry=pool->allocations;entry;entry=entry->next)
        if(entry->leases)return true;
    return false;
}
bool codec_pool_pin(CodecPool *pool,const void *address,uint32_t size,CodecPoolLease *lease)
{
    if(!pool || !pool->base || !address || !size || !lease || lease->pool || lease->allocation)return false;
    uintptr_t value=(uintptr_t)address,base=(uintptr_t)pool->base;
    if(value<base || value-base>=pool->size)return false;
    uint32_t offset=(uint32_t)(value-base);
    for(CodecPoolAllocation *entry=pool->allocations;entry;entry=entry->next) {
        if(offset<entry->offset || offset-entry->offset>=entry->size ||
            size>entry->size-(offset-entry->offset))continue;
        if(entry->leases==UINT32_MAX)return false;
        ++entry->leases;*lease=(CodecPoolLease){pool,entry};return true;
    }
    return false;
}
bool codec_pool_unpin(CodecPoolLease *lease)
{
    if(!lease || !lease->pool || !lease->allocation)return false;
    for(CodecPoolAllocation *entry=lease->pool->allocations;entry;entry=entry->next) {
        if(entry!=lease->allocation)continue;
        if(!entry->leases)return false;
        --entry->leases;*lease=(CodecPoolLease){0};return true;
    }
    return false;
}
