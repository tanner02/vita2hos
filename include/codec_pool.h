#ifndef VITA2HOS_CODEC_POOL_H
#define VITA2HOS_CODEC_POOL_H
#include <stdbool.h>
#include <stdint.h>

typedef struct CodecPoolAllocation CodecPoolAllocation;
typedef struct {
    void *base;
    uint32_t size;
    CodecPoolAllocation *allocations;
} CodecPool;
typedef struct {
    CodecPool *pool;
    CodecPoolAllocation *allocation;
} CodecPoolLease;
typedef enum {
    CODEC_POOL_OK,
    CODEC_POOL_INVALID_POINTER,
    CODEC_POOL_INVALID_SIZE,
    CODEC_POOL_INVALID_ALIGNMENT,
    CODEC_POOL_BUSY
} CodecPoolResult;

/* Caller serializes all operations and retains the backing memory. Metadata
 * lives on the host heap; opening/allocating/freeing never modifies pool bytes.
 * Initialize a new CodecPool to zero. Destruction does not free its backing. */
CodecPoolResult codec_pool_init(CodecPool *pool,void *base,uint32_t size);
void *codec_pool_alloc(CodecPool *pool,uint32_t size,uint32_t alignment);
CodecPoolResult codec_pool_free(CodecPool *pool,void *address);
CodecPoolResult codec_pool_destroy(CodecPool *pool);
bool codec_pool_has_leases(const CodecPool *pool);
/* A lease prevents its allocation and pool from being freed. Internal leases
 * are move-only: do not copy an active lease. Start each lease at zero. */
bool codec_pool_pin(CodecPool *pool,const void *address,uint32_t size,CodecPoolLease *lease);
bool codec_pool_unpin(CodecPoolLease *lease);
#endif
