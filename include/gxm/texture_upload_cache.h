#ifndef GXM_TEXTURE_UPLOAD_CACHE_H
#define GXM_TEXTURE_UPLOAD_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Memoization for guest texture uploads (performance: the game marks its
 * texture state dirty several times per scene and every dirty fire used to
 * re-run the CPU pack/swizzle of every active texture even when the guest
 * bytes were unchanged; measured 59ms median per scene on the dominant
 * group). Entries are keyed by the guest source identity (address+size)
 * and validated by a 64-bit FNV-1a checksum over the staged source bytes,
 * so in-place guest mutation invalidates reuse (checksum mismatch →
 * re-stage). Handles are opaque; the renderer stores its DkMemBlock/DkImage
 * in them and the lifetime rules match the existing staging lists: the
 * caller must have finished GPU work referencing an entry before the cache
 * entry is reset, and must destroy the whole cache before its device. */

#define GXM_TEXTURE_UPLOAD_CACHE_SLOTS 16

typedef struct {
    bool valid;
    uintptr_t source_address;
    size_t source_size;
    uint64_t checksum;
    void *handle; /* opaque renderer object (e.g. DkMemBlock) */
    uint64_t last_use;
} GxmTextureUploadEntry;

typedef struct {
    GxmTextureUploadEntry slots[GXM_TEXTURE_UPLOAD_CACHE_SLOTS];
    uint64_t clock;
    size_t handle_bytes; /* capacity accounting hint for the owner */
} GxmTextureUploadCache;

/* 64-bit FNV-1a over the staged source range; deterministic across runs. */
uint64_t gxm_texture_upload_checksum(const void *data, size_t size);
/* Multi-range variant (mip chains): hashes each range in order. Ranges are
 * hashed in the order given, not sorted — callers pass level order. */
uint64_t gxm_texture_upload_checksum_ranges(const void *data, size_t source_size,
                                            const uint32_t *offsets, const uint32_t *sizes,
                                            unsigned count);

/* Look up an entry. Returns true when the cached handle is reusable: key
 * matches and the current source checksum matches the stored one. On a
 * miss, returns the slot to (re)fill: *out_slot is always set, *out_evicted
 * reports whether the slot previously held another valid handle (the
 * caller must destroy that handle after its GPU work completes). */
bool gxm_texture_upload_cache_lookup(GxmTextureUploadCache *cache, uintptr_t source_address,
                                     size_t source_size, uint64_t checksum,
                                     unsigned *out_slot, bool *out_evicted);

/* Commit a freshly staged handle into a slot obtained from lookup. */
void gxm_texture_upload_cache_commit(GxmTextureUploadCache *cache, unsigned slot,
                                     uintptr_t source_address, size_t source_size,
                                     uint64_t checksum, void *handle, size_t handle_bytes);

/* Invalidate one slot (e.g. owner destroyed the handle explicitly). */
void gxm_texture_upload_cache_invalidate(GxmTextureUploadCache *cache, unsigned slot);
/* Invalidate a slot and hand its handle back to the owner (deferred
 * destroy, e.g. pushing an evicted block onto a per-scene staging list).
 * Returns false when the slot was empty. */
bool gxm_texture_upload_cache_take(GxmTextureUploadCache *cache, unsigned slot, void **out_handle);
/* Number of valid slots (owner teardown helper). */
unsigned gxm_texture_upload_cache_count(const GxmTextureUploadCache *cache);
void gxm_texture_upload_cache_reset(GxmTextureUploadCache *cache);

#endif
