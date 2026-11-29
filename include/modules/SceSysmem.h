#ifndef SCE_SYSMEM_H
#define SCE_SYSMEM_H

#include <deko3d.h>
#include <stdbool.h>
#include <psp2/types.h>

typedef struct VitaMemBlockInfo {
    uint32_t index;
    SceUID uid;
    void *base;
    uint32_t size;
    DkMemBlock dk_memblock;
    uint32_t references;
} VitaMemBlockInfo;

typedef struct { const VitaMemBlockInfo *block; } SceSysmemLease;

int SceSysmem_init(DkDevice dk_device);
/* Refuses teardown while acquired spans remain, retaining the GPU device's
 * mappings. Caller must release leases or exit the complete native process. */
int SceSysmem_finish(void);
SceUID SceSysmem_get_next_uid(void);
/* Internal graphics callers must keep the guest allocation alive while using
 * these borrowed metadata/mapping values, including queued GPU references. */
VitaMemBlockInfo *SceSysmem_get_vita_memblock_info_for_addr(const void *addr);
DkMemBlock SceSysmem_get_dk_memblock_for_addr(const void *addr);
/* Internal move-only ownership pins. Zero-initialize leases; do not copy or
 * concurrently operate on one lease. FreeMemBlock hides the UID immediately
 * while a lease keeps its memory and GPU mapping alive until release. */
bool SceSysmem_acquire_span(const void *address,uint32_t size,SceSysmemLease *lease);
bool SceSysmem_release_span(SceSysmemLease *lease);

#endif
