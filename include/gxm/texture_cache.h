#ifndef GXM_TEXTURE_CACHE_H
#define GXM_TEXTURE_CACHE_H

#include "gxm/texture_layout.h"
#include "gxm/staging_pool.h"

typedef struct GxmTextureCacheEntry GxmTextureCacheEntry;
/* Owned by one context, under the same serialization as its command buffer. */
typedef struct {
    GxmTextureCacheEntry *head;
    size_t bytes, max_bytes;
    unsigned count, max_count;
} GxmTextureCache;

bool gxm_texture_cache_find(GxmTextureCache *cache, const GxmTextureMipChain *chain,
    const void *source, size_t source_size, DkImage *image);
/* Optional optimization: failure leaves the uploaded block on active. Successful
 * insertion transfers its existing node to the cache; it cannot be pooled while
 * cached. Source bytes, all levels and image layout must match before reuse. */
bool gxm_texture_cache_store(GxmTextureCache *cache, GxmStagingBlock **active,
    DkMemBlock block, const GxmTextureMipChain *chain, const void *source,
    size_t source_size, const DkImage *image);
/* Evicted nodes return to active, never directly to the available pool. The
 * caller must finish submitted GPU work before retiring that list. */
void gxm_texture_cache_clear(GxmTextureCache *cache, GxmStagingBlock **active);

#endif
