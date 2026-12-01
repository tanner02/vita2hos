#ifndef LOAD_PREFLIGHT_H
#define LOAD_PREFLIGHT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {uint64_t start,size;} LoadPreflightRegion;
typedef struct {
    uint32_t segment_index,region_index;
    uint64_t guest_start,guest_end,region_start,region_end;
} LoadPreflightConflict;
typedef bool (*LoadPreflightRead)(void *user,uint64_t offset,void *data,size_t size);
/* An advisory metadata check only. A nonzero tag identifies layout metadata,
 * not executable contents. False always proceeds through the complete loader.
 * Unsupported, malformed or unreadable metadata returns false and tag zero.
 * At most 64 program headers and their SELF descriptors are read. */
bool load_preflight_conflict(LoadPreflightRead read,void *user,uint64_t file_size,
    const LoadPreflightRegion *regions,size_t region_count,uint64_t *layout_tag);
bool load_preflight_conflict_detail(LoadPreflightRead read,void *user,uint64_t file_size,
    const LoadPreflightRegion *regions,size_t region_count,uint64_t *layout_tag,
    LoadPreflightConflict *detail);
#endif
