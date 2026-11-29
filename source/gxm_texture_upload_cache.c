#include "gxm/texture_upload_cache.h"

#include <string.h>

uint64_t gxm_texture_upload_checksum(const void *data, size_t size)
{
    const uint8_t *bytes = data;
    uint64_t hash = 0xcbf29ce484222325ULL;
    if (!bytes) return hash;
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

uint64_t gxm_texture_upload_checksum_ranges(const void *data, size_t source_size,
                                            const uint32_t *offsets, const uint32_t *sizes,
                                            unsigned count)
{
    const uint8_t *base = data;
    uint64_t hash = 0xcbf29ce484222325ULL;
    if (!base) return hash;
    for (unsigned i = 0; i < count; ++i) {
        if (offsets[i] > source_size || sizes[i] > source_size - offsets[i]) continue;
        const uint8_t *bytes = base + offsets[i];
        for (uint32_t j = 0; j < sizes[i]; ++j) {
            hash ^= bytes[j];
            hash *= 0x100000001b3ULL;
        }
    }
    return hash;
}

static uint64_t cache_clock_next(GxmTextureUploadCache *cache)
{
    /* Monotonic: a modular clock breaks LRU ordering on wrap. */
    return ++cache->clock;
}

bool gxm_texture_upload_cache_lookup(GxmTextureUploadCache *cache, uintptr_t source_address,
                                     size_t source_size, uint64_t checksum,
                                     unsigned *out_slot, bool *out_evicted)
{
    if (out_evicted) *out_evicted = false;
    if (!cache || !out_slot) return false;

    /* Hit: key + checksum both match. LRU refresh via the shared clock. */
    for (unsigned i = 0; i < GXM_TEXTURE_UPLOAD_CACHE_SLOTS; ++i) {
        GxmTextureUploadEntry *entry = &cache->slots[i];
        if (entry->valid && entry->source_address == source_address
            && entry->source_size == source_size) {
            if (entry->checksum == checksum) {
                entry->last_use = cache_clock_next(cache);
                *out_slot = i;
                if (out_evicted) *out_evicted = false;
                return true;
            }
            /* Same identity, different content: the guest mutated the bytes
             * in place. Reuse the slot; the caller destroys the stale
             * handle after its GPU work completes and stages fresh data. */
            entry->last_use = cache_clock_next(cache);
            *out_slot = i;
            if (out_evicted) *out_evicted = true;
            return false;
        }
    }

    /* Miss: prefer an empty slot, else evict the least recently used. */
    unsigned victim = GXM_TEXTURE_UPLOAD_CACHE_SLOTS;
    uint64_t oldest = UINT64_MAX;
    for (unsigned i = 0; i < GXM_TEXTURE_UPLOAD_CACHE_SLOTS; ++i) {
        GxmTextureUploadEntry *entry = &cache->slots[i];
        if (!entry->valid) {
            victim = i;
            break;
        }
        if (entry->last_use < oldest) {
            oldest = entry->last_use;
            victim = i;
        }
    }
    if (victim == GXM_TEXTURE_UPLOAD_CACHE_SLOTS) {
        *out_slot = 0;
        return false;
    }
    if (out_evicted) *out_evicted = cache->slots[victim].valid;
    *out_slot = victim;
    return false;
}

void gxm_texture_upload_cache_commit(GxmTextureUploadCache *cache, unsigned slot,
                                     uintptr_t source_address, size_t source_size,
                                     uint64_t checksum, void *handle, size_t handle_bytes)
{
    if (!cache || slot >= GXM_TEXTURE_UPLOAD_CACHE_SLOTS) return;
    GxmTextureUploadEntry *entry = &cache->slots[slot];
    entry->valid = true;
    entry->source_address = source_address;
    entry->source_size = source_size;
    entry->checksum = checksum;
    entry->handle = handle;
    entry->last_use = cache_clock_next(cache);
    cache->handle_bytes += handle_bytes;
}

void gxm_texture_upload_cache_invalidate(GxmTextureUploadCache *cache, unsigned slot)
{
    if (!cache || slot >= GXM_TEXTURE_UPLOAD_CACHE_SLOTS) return;
    GxmTextureUploadEntry *entry = &cache->slots[slot];
    if (entry->valid) {
        entry->valid = false;
        entry->handle = NULL;
        entry->last_use = 0;
    }
}

bool gxm_texture_upload_cache_take(GxmTextureUploadCache *cache, unsigned slot, void **out_handle)
{
    if (!cache || slot >= GXM_TEXTURE_UPLOAD_CACHE_SLOTS || !out_handle) return false;
    GxmTextureUploadEntry *entry = &cache->slots[slot];
    if (!entry->valid) return false;
    *out_handle = entry->handle;
    entry->valid = false;
    entry->handle = NULL;
    entry->last_use = 0;
    return true;
}

unsigned gxm_texture_upload_cache_count(const GxmTextureUploadCache *cache)
{
    if (!cache) return 0;
    unsigned count = 0;
    for (unsigned i = 0; i < GXM_TEXTURE_UPLOAD_CACHE_SLOTS; ++i)
        if (cache->slots[i].valid) count++;
    return count;
}

void gxm_texture_upload_cache_reset(GxmTextureUploadCache *cache)
{
    if (!cache) return;
    memset(cache->slots, 0, sizeof(cache->slots));
    cache->clock = 0;
    cache->handle_bytes = 0;
}
