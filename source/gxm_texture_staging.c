#include <stdlib.h>
#include <string.h>

#include "gxm/texture_staging.h"
#ifdef __SWITCH__
#include "media_perf.h"
static MediaPerfBudget yuv_stage_perf;
#endif

int gxm_texture_allocate_image_pooled(DkDevice device, GxmTextureStaging **list,
    GxmStagingPool *pool, uint64_t size, DkMemBlock *block)
{
    if (!block) return SCE_GXM_ERROR_INVALID_POINTER;
    *block = NULL;
    if (!list) return SCE_GXM_ERROR_INVALID_POINTER;
    if (!size) return SCE_GXM_ERROR_INVALID_VALUE;
    if (size > UINT32_MAX - (DK_MEMBLOCK_ALIGNMENT - 1U))
        return SCE_GXM_ERROR_OUT_OF_MEMORY;
    uint32_t allocation = ((uint32_t)size + DK_MEMBLOCK_ALIGNMENT - 1U) & ~(DK_MEMBLOCK_ALIGNMENT - 1U);
    GxmTextureStaging *entry=gxm_staging_acquire(pool,device,allocation,
        DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!entry) return SCE_GXM_ERROR_OUT_OF_MEMORY;
    entry->next = *list; *list = entry; *block = entry->block;
    return 0;
}

int gxm_texture_stage_data_pooled(DkDevice device, GxmTextureStaging **list,
    GxmStagingPool *pool, const void *data, uint32_t size, DkMemBlock *block)
{
    if (!block) return SCE_GXM_ERROR_INVALID_POINTER;
    *block = NULL;
    if (!list || !data) return SCE_GXM_ERROR_INVALID_POINTER;
    if (!size) return SCE_GXM_ERROR_INVALID_VALUE;
    if (size > UINT32_MAX - (DK_MEMBLOCK_ALIGNMENT - 1U))
        return SCE_GXM_ERROR_OUT_OF_MEMORY;
    uint32_t allocation = (size + DK_MEMBLOCK_ALIGNMENT - 1U) & ~(DK_MEMBLOCK_ALIGNMENT - 1U);
    GxmTextureStaging *entry=gxm_staging_acquire(pool,device,allocation,
        DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!entry) return SCE_GXM_ERROR_OUT_OF_MEMORY;
    void *destination = dkMemBlockGetCpuAddr(entry->block);
    if (!destination) {
        gxm_staging_block_destroy(entry);
        return SCE_GXM_ERROR_INVALID_POINTER;
    }
    memcpy(destination, data, size);
    memset((char *)destination + size, 0, allocation - size);
    entry->next = *list;
    *list = entry;
    *block = entry->block;
    return 0;
}

int gxm_texture_stage_pooled(DkDevice device, GxmTextureStaging **list,
    GxmStagingPool *pool, const GxmTextureLayout *layout,
    const void *source, size_t source_size, DkMemBlock *block)
{
    if (!list || !layout || !source || !block)
        return SCE_GXM_ERROR_INVALID_POINTER;
    *block = NULL;
    if (source_size < layout->source_size || layout->size == 0)
        return SCE_GXM_ERROR_INVALID_VALUE;
    if (layout->size > UINT32_MAX - (DK_MEMBLOCK_ALIGNMENT - 1))
        return SCE_GXM_ERROR_OUT_OF_MEMORY;

    const uint32_t size = (layout->size + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1);
#ifdef __SWITCH__
    uint64_t t0=layout->yuv_format?media_perf_begin():0;
    unsigned available=pool?pool->count:0;
#endif
    GxmTextureStaging *entry=gxm_staging_acquire(pool,device,size,
        DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
    if (!entry) return SCE_GXM_ERROR_OUT_OF_MEMORY;
#ifdef __SWITCH__
    uint64_t t1=media_perf_tick(t0);bool reused=pool && pool->count<available;
#endif

    void *destination=dkMemBlockGetCpuAddr(entry->block);
    if (!destination) {
        gxm_staging_block_destroy(entry);
        return SCE_GXM_ERROR_INVALID_POINTER;
    }

#ifdef __SWITCH__
    uint64_t t2=media_perf_tick(t0);
#endif
    /* Guest texture memory can be CPU-uncached. Convert from one sequential
     * snapshot instead of repeatedly loading small luma/chroma groups from it.
     * This is optional: allocation pressure retains the direct conversion. */
    void *snapshot=layout->yuv_format?malloc(layout->source_size):NULL;
    if(snapshot)memcpy(snapshot,source,layout->source_size);
#ifdef __SWITCH__
    uint64_t copied=media_perf_tick(t0);bool snapshotted=snapshot!=NULL;
#endif
    int ret = gxm_texture_pack_linear(layout, snapshot?snapshot:source,
                                      snapshot?layout->source_size:source_size,
                                      destination, size);
    free(snapshot);
#ifdef __SWITCH__
    uint64_t t3=media_perf_tick(t0);
#endif
    /* Pack through the CPU cache, then make every write visible before the
     * block can be published to commands that read it on the GPU. */
    if (!ret && dkMemBlockFlushCpuCache(entry->block, 0, size) != DkResult_Success)
        ret = SCE_GXM_ERROR_INVALID_VALUE;
#ifdef __SWITCH__
    uint64_t t4=media_perf_tick(t0);unsigned call;
    if(media_perf_claim(&yuv_stage_perf,t0,t4,false,&call))media_perf_record(
        "GXM_YUV_STAGE call=%u source=%u output=%u reused=%u snapshot=%u acquire_us=%" PRIu64 " map_us=%" PRIu64 " copy_us=%" PRIu64 " convert_us=%" PRIu64 " flush_us=%" PRIu64 " result=0x%08x",
        call,layout->source_size,size,(unsigned)reused,(unsigned)snapshotted,media_perf_us(t0,t1),media_perf_us(t1,t2),media_perf_us(t2,copied),media_perf_us(copied,t3),media_perf_us(t3,t4),(unsigned)ret);
#endif
    if (ret != 0) {
        gxm_staging_block_destroy(entry);
        return ret;
    }
    entry->next = *list;
    *list = entry;
    *block = entry->block;
    return 0;
}

void gxm_texture_staging_release(GxmTextureStaging **list)
{
    gxm_staging_retire(NULL,list);
}

int gxm_texture_allocate_image(DkDevice device,GxmTextureStaging **list,
    uint64_t size,DkMemBlock *block)
{ return gxm_texture_allocate_image_pooled(device,list,NULL,size,block); }

int gxm_texture_stage_data(DkDevice device,GxmTextureStaging **list,
    const void *data,uint32_t size,DkMemBlock *block)
{ return gxm_texture_stage_data_pooled(device,list,NULL,data,size,block); }

int gxm_texture_stage(DkDevice device,GxmTextureStaging **list,const GxmTextureLayout *layout,
    const void *source,size_t source_size,DkMemBlock *block)
{ return gxm_texture_stage_pooled(device,list,NULL,layout,source,source_size,block); }
