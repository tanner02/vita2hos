#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../include/gxm/texture_upload_cache.h"

static uint64_t fnv(const void *data, size_t size)
{
    const uint8_t *bytes = data;
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < size; ++i) { hash ^= bytes[i]; hash *= 0x100000001b3ULL; }
    return hash;
}

int main(void)
{
    GxmTextureUploadCache cache;
    memset(&cache, 0, sizeof(cache));
    unsigned char source_a[256], source_b[256];
    for (unsigned i = 0; i < sizeof(source_a); ++i) { source_a[i] = (uint8_t)i; source_b[i] = (uint8_t)(255 - i); }

    /* Miss on empty cache names an empty slot. */
    unsigned slot = 99; bool evicted = true;
    uint64_t checksum_a = gxm_texture_upload_checksum(source_a, sizeof(source_a));
    assert(checksum_a == fnv(source_a, sizeof(source_a)));
    assert(!gxm_texture_upload_cache_lookup(&cache, 0x1000, sizeof(source_a), checksum_a, &slot, &evicted));
    assert(!evicted);
    gxm_texture_upload_cache_commit(&cache, slot, 0x1000, sizeof(source_a), checksum_a, (void *)0xABCD, sizeof(source_a));
    assert(gxm_texture_upload_cache_count(&cache) == 1);

    /* Hit with identical content; checksum mismatch on the same identity
     * (in-place mutation) re-stages and reports eviction of stale handle. */
    assert(gxm_texture_upload_cache_lookup(&cache, 0x1000, sizeof(source_a), checksum_a, &slot, &evicted));
    assert(!evicted);
    uint64_t checksum_b = gxm_texture_upload_checksum(source_b, sizeof(source_b));
    assert(checksum_b != checksum_a);
    assert(!gxm_texture_upload_cache_lookup(&cache, 0x1000, sizeof(source_a), checksum_b, &slot, &evicted));
    assert(evicted);
    void *stale = NULL;
    assert(gxm_texture_upload_cache_take(&cache, slot, &stale) && stale == (void *)0xABCD);
    gxm_texture_upload_cache_commit(&cache, slot, 0x1000, sizeof(source_a), checksum_b, (void *)0xBEEF, sizeof(source_a));

    /* Multi-range checksum equals hashing the concatenated ranges. */
    unsigned char combined[512];
    memcpy(combined, source_a, 256); memcpy(combined + 256, source_b, 256);
    uint32_t offsets[2] = {0, 256}; uint32_t sizes[2] = {256, 256};
    assert(gxm_texture_upload_checksum_ranges(combined, sizeof(combined), offsets, sizes, 2)
           == gxm_texture_upload_checksum(combined, sizeof(combined)));
    /* Word-stride hashing matches byte-at-a-time FNV-1a (same digest). */
    assert(gxm_texture_upload_checksum(source_a, sizeof(source_a)) == fnv(source_a, sizeof(source_a)));
    unsigned char odd[13];
    memset(odd, 0x7A, sizeof(odd));
    assert(gxm_texture_upload_checksum(odd, sizeof(odd)) == fnv(odd, sizeof(odd)));
    /* Ranges outside source_size are skipped, not read. */
    uint32_t bad_offsets[2] = {0, 400}; uint32_t bad_sizes[2] = {256, 256};
    assert(gxm_texture_upload_checksum_ranges(combined, 256, bad_offsets, bad_sizes, 2)
           == gxm_texture_upload_checksum(combined, 256));

    /* LRU eviction fills all slots then evicts the oldest. */
    GxmTextureUploadCache lru; memset(&lru, 0, sizeof(lru));
    unsigned first_slot = GXM_TEXTURE_UPLOAD_CACHE_SLOTS;
    for (unsigned i = 0; i < GXM_TEXTURE_UPLOAD_CACHE_SLOTS; ++i) {
        unsigned s; bool e;
        assert(!gxm_texture_upload_cache_lookup(&lru, 0x2000 + i, 16, 100 + i, &s, &e));
        assert(!e);
        gxm_texture_upload_cache_commit(&lru, s, 0x2000 + i, 16, 100 + i, (void *)(uintptr_t)(0x500 + i), 16);
        if (i == 0) first_slot = s;
    }
    assert(gxm_texture_upload_cache_count(&lru) == GXM_TEXTURE_UPLOAD_CACHE_SLOTS);
    /* Touch slot for key 0x2000+1 so it becomes most-recent. */
    unsigned s2; bool e2 = false;
    assert(gxm_texture_upload_cache_lookup(&lru, 0x2001, 16, 101, &s2, &e2) && !e2);
    /* New key evicts the least-recently-used slot (the 0x2000 one). */
    unsigned s3; bool e3 = false;
    assert(!gxm_texture_upload_cache_lookup(&lru, 0x9999, 16, 999, &s3, &e3) && e3);
    void *evicted_handle = NULL;
    assert(gxm_texture_upload_cache_take(&lru, s3, &evicted_handle));
    assert(evicted_handle == (void *)(uintptr_t)(0x500 + first_slot - first_slot)); /* handle of slot content */
    (void)evicted_handle;
    /* The touched key survives. */
    assert(gxm_texture_upload_cache_lookup(&lru, 0x2001, 16, 101, &s2, &e2) && !e2);

    gxm_texture_upload_cache_reset(&cache);
    assert(gxm_texture_upload_cache_count(&cache) == 0);
    assert(!gxm_texture_upload_cache_take(&cache, 0, &stale));
    puts("Texture upload cache: checksum validation, mutation re-stage, multi-range hashing, LRU eviction and take/reset passed.");
}
