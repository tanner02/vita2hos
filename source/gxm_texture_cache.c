#include <string.h>
#include "gxm/texture_cache.h"
#include "byte_equal.h"
#ifdef __SWITCH__
#include "media_perf.h"
static MediaPerfBudget yuv_cache_perf;
#endif

/* Inspired by ZCode's texture-upload cache (bc4c041). Keep persistent ownership
 * separate from scene staging and compare owned bytes instead of a checksum. */
struct GxmTextureCacheEntry {
    GxmTextureCacheEntry *next;
    GxmStagingBlock *storage;
    GxmTextureMipChain chain;
    const void *source;
    DkImage image;
    size_t cost;
    unsigned char snapshot[];
};

static bool valid_source(const GxmTextureMipChain *chain, const void *source, size_t size)
{
    if (!chain || !source || !chain->count || chain->count>GXM_TEXTURE_MAX_MIP_LEVELS ||
        !chain->source_size || chain->source_size>size) return false;
    for (unsigned i=0;i<chain->count;++i)
        if (chain->offsets[i]>chain->source_size || !chain->levels[i].source_size ||
            chain->levels[i].source_size>chain->source_size-chain->offsets[i]) return false;
    return true;
}

static bool same_chain(const GxmTextureMipChain *a, const GxmTextureMipChain *b)
{
    if (a->count!=b->count || a->source_size!=b->source_size) return false;
    for (unsigned i=0;i<a->count;++i) {
        const GxmTextureLayout *x=&a->levels[i], *y=&b->levels[i];
        if (a->offsets[i]!=b->offsets[i] || x->format!=y->format ||
            memcmp(x->swizzle,y->swizzle,sizeof(x->swizzle)) ||
            x->width!=y->width || x->height!=y->height || x->pitch!=y->pitch || x->size!=y->size ||
            x->source_type!=y->source_type || x->source_width!=y->source_width ||
            x->source_height!=y->source_height || x->source_pitch!=y->source_pitch ||
            x->source_size!=y->source_size || x->bytes_per_pixel!=y->bytes_per_pixel ||
            x->block_bytes!=y->block_bytes || x->yuv_format!=y->yuv_format ||
            x->yuv_profile!=y->yuv_profile || x->gamma_expand!=y->gamma_expand) return false;
    }
    return true;
}

bool gxm_texture_cache_find(GxmTextureCache *cache, const GxmTextureMipChain *chain,
    const void *source, size_t size, DkImage *image)
{
    if (!cache || !image || !valid_source(chain,source,size)) return false;
    for (GxmTextureCacheEntry **slot=&cache->head;*slot;slot=&(*slot)->next) {
        GxmTextureCacheEntry *entry=*slot;
        if (entry->source!=source || !same_chain(chain,&entry->chain) ||
            !v2h_bytes_equal(entry->snapshot,source,chain->source_size)) continue;
        *slot=entry->next;entry->next=cache->head;cache->head=entry;
        *image=entry->image;
        return true;
    }
    return false;
}

static void evict(GxmTextureCache *cache, GxmTextureCacheEntry **slot, GxmStagingBlock **active)
{
    GxmTextureCacheEntry *entry=*slot;
    *slot=entry->next;
    entry->storage->next=*active;*active=entry->storage;
    cache->bytes-=entry->cost;--cache->count;
    free(entry);
}

bool gxm_texture_cache_store(GxmTextureCache *cache, GxmStagingBlock **active,
    DkMemBlock block, const GxmTextureMipChain *chain, const void *source,
    size_t size, const DkImage *image)
{
    if (!cache || !active || !image || !block || !cache->max_count ||
        !valid_source(chain,source,size)) return false;
    GxmStagingBlock **node=active;
    while (*node && (*node)->block!=block) node=&(*node)->next;
    if (!*node) return false;
    size_t overhead=sizeof(GxmTextureCacheEntry);
    if (overhead>SIZE_MAX-chain->source_size) return false;
    size_t allocation=overhead+chain->source_size;
    if ((*node)->size>SIZE_MAX-allocation) return false;
    size_t cost=allocation+(*node)->size;
    if (cost>cache->max_bytes) return false;
#ifdef __SWITCH__
    uint64_t t0=chain->levels[0].yuv_format?media_perf_begin():0;
#endif
    GxmTextureCacheEntry *entry=malloc(allocation);
    if (!entry) return false;
    *entry=(GxmTextureCacheEntry){.storage=*node,.chain=*chain,.source=source,
        .image=*image,.cost=cost};
#ifdef __SWITCH__
    uint64_t t1=media_perf_tick(t0);
#endif
    memcpy(entry->snapshot,source,chain->source_size);
#ifdef __SWITCH__
    uint64_t t2=media_perf_tick(t0);
#endif
    /* Detach before eviction changes active-list links. No allocation is needed
     * to defer an eviction, even under memory pressure. */
    *node=entry->storage->next;entry->storage->next=NULL;
    while (cache->count>=cache->max_count || cache->bytes>cache->max_bytes-cost) {
        GxmTextureCacheEntry **oldest=&cache->head;
        while ((*oldest)->next) oldest=&(*oldest)->next;
        evict(cache,oldest,active);
    }
    entry->next=cache->head;cache->head=entry;
    cache->bytes+=cost;++cache->count;
#ifdef __SWITCH__
    uint64_t t3=media_perf_tick(t0);unsigned call;
    if(media_perf_claim(&yuv_cache_perf,t0,t3,false,&call))media_perf_record(
        "GXM_YUV_CACHE call=%u source=%u cost=%zu entries=%u retained=%zu alloc_us=%" PRIu64 " copy_us=%" PRIu64 " publish_us=%" PRIu64,
        call,chain->source_size,cost,cache->count,cache->bytes,media_perf_us(t0,t1),media_perf_us(t1,t2),media_perf_us(t2,t3));
#endif
    return true;
}

void gxm_texture_cache_clear(GxmTextureCache *cache, GxmStagingBlock **active)
{
    if (!cache || !active) return;
    while (cache->head) evict(cache,&cache->head,active);
}
