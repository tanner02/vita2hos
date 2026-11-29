#include <assert.h>

#include "../../source/modules/SceSysmem.c"

static bool fail_mapping;
static unsigned int live_mappings;
static uint32_t mapped_size;

void log_printf(const char *format, ...) { (void)format; }
DkMemBlock dk_map_memblock(DkDevice device, void *addr, uint32_t size, uint32_t flags)
{
    (void)device;
    (void)addr;
    (void)flags;
    mapped_size = size;
    if (fail_mapping)
        return NULL;
    live_mappings++;
    return malloc(1);
}
void dkMemBlockDestroy(DkMemBlock block)
{
    assert(block != NULL && live_mappings > 0);
    live_mappings--;
    free(block);
}

static void span_lifetime(void)
{
    assert(!SceSysmem_init(NULL));
    SceUID uid=sceKernelAllocMemBlock("leased",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,4096,NULL);
    void *base;assert(uid>0 && !sceKernelGetMemBlockBase(uid,&base));
    SceSysmemLease first={0},second={0};
    assert(!SceSysmem_acquire_span(base,0,&first));
    assert(!SceSysmem_acquire_span((unsigned char *)base+4095,2,&first));
    assert(SceSysmem_acquire_span(base,4096,&first));
    assert(!SceSysmem_acquire_span(base,1,&first));
    assert(SceSysmem_acquire_span((unsigned char *)base+128,256,&second));
    assert(!sceKernelFreeMemBlock(uid) && live_mappings==1);
    void *sentinel=(void *)1;assert((uint32_t)sceKernelGetMemBlockBase(uid,&sentinel)==SCE_KERNEL_ERROR_INVALID_UID && sentinel==(void *)1);
    assert((uint32_t)sceKernelFindMemBlockByAddr(base,1)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    SceSysmemLease stale={0};assert(!SceSysmem_acquire_span(base,1,&stale));
    memset(base,0x5a,4096); /* Both memory and GPU mapping survive UID removal. */
    assert(SceSysmem_finish()==-1 && live_mappings==1);
    assert(SceSysmem_release_span(&first) && live_mappings==1);
    assert(!SceSysmem_release_span(&first));
    assert(SceSysmem_release_span(&second) && live_mappings==0);
    assert(!SceSysmem_finish());
    assert(!SceSysmem_init(NULL));
    uid=sceKernelAllocMemBlock("registered lease",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,4096,NULL);
    assert(uid>0 && !sceKernelGetMemBlockBase(uid,&base));
    assert(SceSysmem_acquire_span(base,4096,&first));
    assert(SceSysmem_finish()==-1 && live_mappings==1);
    assert(SceSysmem_init(NULL)==-1);
    assert(!sceKernelGetMemBlockBase(uid,&sentinel) && sentinel==base);
    assert(SceSysmem_release_span(&first));
    assert(!SceSysmem_finish() && !live_mappings);
    assert(!SceSysmem_finish());
}

static void natural_alignment(void)
{
    const SceKernelMemBlockType types[]={SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
        SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
        SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW,SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW};
    for(unsigned i=0;i<sizeof(types)/sizeof(types[0]);++i) {
        void *base=NULL;
        SceUID uid=sceKernelAllocMemBlock("natural",types[i],3U<<20,NULL);
        assert(uid>0 && !sceKernelGetMemBlockBase(uid,&base));
        assert(!((uintptr_t)base&((1U<<20)-1)) && mapped_size==(3U<<20));
        assert(!sceKernelFreeMemBlock(uid) && !live_mappings);
    }
    const uint32_t sizes[]={4096,3*4096,65536,3*65536,1U<<20,3U<<20};
    for(unsigned i=0;i<sizeof(sizes)/sizeof(sizes[0]);++i) {
        SceKernelAllocMemBlockOpt opt={.size=sizeof(opt),.attr=SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT,.alignment=4096};
        void *base=NULL;
        SceUID uid=sceKernelAllocMemBlock("size alignment",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,sizes[i],&opt);
        assert(uid>0 && !sceKernelGetMemBlockBase(uid,&base));
        assert(!((uintptr_t)base&((sizes[i]&(0u-sizes[i]))-1)));
        assert(mapped_size==sizes[i] && !sceKernelFreeMemBlock(uid) && !live_mappings);
    }
    assert((uint32_t)sceKernelAllocMemBlock("physical too small",SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW,4096,NULL)==SCE_KERNEL_ERROR_ILLEGAL_SIZE);
    assert((uint32_t)sceKernelAllocMemBlock("physical uncached too small",SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW,4096,NULL)==SCE_KERNEL_ERROR_ILLEGAL_SIZE);
}

int main(void)
{
    void *base;
    assert(SceSysmem_init(NULL) == 0);
    natural_alignment();
    assert((uint32_t)sceKernelFreeMemBlock(-1) == SCE_KERNEL_ERROR_INVALID_UID);
    assert((uint32_t)sceKernelGetMemBlockBase(-1, &base) == SCE_KERNEL_ERROR_INVALID_UID);
    assert((uint32_t)sceKernelAllocMemBlock("zero", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 0, NULL) ==
           SCE_KERNEL_ERROR_ILLEGAL_SIZE);
    assert((uint32_t)sceKernelAllocMemBlock("odd", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 4097, NULL) ==
           SCE_KERNEL_ERROR_ILLEGAL_SIZE);

    SceKernelAllocMemBlockOpt opt = {
        .size = sizeof(opt),
        .attr = SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT,
        .alignment = 65536,
    };
    SceUID uid = sceKernelAllocMemBlock("aligned", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 4096, &opt);
    assert(uid > 0);
    assert(sceKernelGetMemBlockBase(uid, &base) == 0);
    assert((uintptr_t)base % opt.alignment == 0);
    assert(mapped_size == 4096 && live_mappings == 1);
    for (unsigned int i = 0; i < 4096; i++)
        assert(((unsigned char *)base)[i] == 0);
    VitaMemBlockInfo *block = SceSysmem_get_vita_memblock_info_for_addr(base);
    assert(block && block->uid == uid);
    assert(SceSysmem_get_vita_memblock_info_for_addr((char *)base + 4095) == block);
    assert(SceSysmem_get_vita_memblock_info_for_addr((char *)base + 4096) == NULL);
    assert(sceKernelFindMemBlockByAddr(base,0)==uid);
    assert(sceKernelFindMemBlockByAddr(base,4096)==uid);
    assert(sceKernelFindMemBlockByAddr((char *)base+4095,1)==uid);
    assert(sceKernelFindMemBlockByAddr((char *)base+128,3968)==uid);
    assert((uint32_t)sceKernelFindMemBlockByAddr((char *)base+128,3969)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    assert((uint32_t)sceKernelFindMemBlockByAddr(base,4097)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    assert((uint32_t)sceKernelFindMemBlockByAddr((char *)base+4096,0)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    assert((uint32_t)sceKernelFindMemBlockByAddr((void *)((uintptr_t)base-1),1)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    assert((uint32_t)sceKernelFindMemBlockByAddr((void *)(UINTPTR_MAX-1),16)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    assert((uint32_t)sceKernelFindMemBlockByAddr(NULL,0)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    assert((uint32_t)sceKernelFindMemBlockByAddr(base,UINT32_MAX)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    uintptr_t old_address=(uintptr_t)base;
    assert((uint32_t)sceKernelGetMemBlockBase(uid, NULL) == SCE_KERNEL_ERROR_ILLEGAL_ADDR);
    assert(sceKernelFreeMemBlock(uid) == 0);
    assert(live_mappings == 0);
    assert((uint32_t)sceKernelFindMemBlockByAddr((void *)old_address,0)==SCE_KERNEL_ERROR_BLOCK_ERROR);
    assert((uint32_t)sceKernelFreeMemBlock(uid) == SCE_KERNEL_ERROR_INVALID_UID);
    assert((uint32_t)sceKernelGetMemBlockBase(uid, &base) == SCE_KERNEL_ERROR_INVALID_UID);

    opt.alignment = 6000;
    assert((uint32_t)sceKernelAllocMemBlock("bad", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 4096, &opt) ==
           SCE_KERNEL_ERROR_INVALID_ARGUMENT);
    opt.size = 4;
    assert((uint32_t)sceKernelAllocMemBlock("short", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 4096, &opt) ==
           SCE_KERNEL_ERROR_INVALID_ARGUMENT_SIZE);

    uid = sceKernelAllocMemBlock("cdram", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 256 * 1024, NULL);
    assert(uid > 0 && sceKernelGetMemBlockBase(uid, &base) == 0);
    assert((uintptr_t)base % (256 * 1024) == 0);
    assert(sceKernelFreeMemBlock(uid) == 0);

    fail_mapping = true;
    assert((uint32_t)sceKernelAllocMemBlock("map fail", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 4096, NULL) ==
           SCE_KERNEL_ERROR_NO_MEMORY);
    assert(vita_memblock_info_dict_size(g_vita_memblock_infos) == 0 && live_mappings == 0);
    fail_mapping = false;
    for (unsigned int i = 0; i < 1000; i++) {
        uid = sceKernelAllocMemBlock("cycle", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 4096, NULL);
        assert(uid > 0 && sceKernelFreeMemBlock(uid) == 0);
    }
    assert(vita_memblock_info_dict_size(g_vita_memblock_infos) == 0 && live_mappings == 0);
    SceUID retained[3];
    for (unsigned i = 0; i < 3; ++i) {
        retained[i] = sceKernelAllocMemBlock("retained", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
                                           (i + 1) * 4096, NULL);
        assert(retained[i] > 0);
    }
    assert(live_mappings == 3);
    assert(sceKernelFreeMemBlock(retained[1]) == 0 && live_mappings == 2);
    /* Process cleanup must release only remaining mappings, exactly once. */
    SceSysmem_finish();
    assert(live_mappings == 0 && g_dk_device == NULL);
    assert(SceSysmem_init(NULL) == 0);
    assert(vita_memblock_info_dict_size(g_vita_memblock_infos) == 0);
    SceSysmem_finish();
    atomic_store(&g_last_uid,0xffff);
    assert(SceSysmem_get_next_uid()==0xffff);
    assert(SceSysmem_get_next_uid()==0x10100);
    assert(SceSysmem_get_next_uid()==0x10101);
    span_lifetime();
    puts("SceSysmem regression checks and retained-span lifetime/checked teardown passed.");
    return 0;
}
