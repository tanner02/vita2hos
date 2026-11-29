#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "gxm/texture_cache.h"

static bool fail_snapshot;
static void *snapshot_alloc(size_t n) { return fail_snapshot ? NULL : malloc(n); }
#define malloc snapshot_alloc
#include "../../source/gxm_texture_cache.c"
#undef malloc

typedef struct { unsigned value; bool pending; } FakeBlock;
static unsigned live, created;
DkMemBlock dkMemBlockCreate(const DkMemBlockMaker *maker)
{
    assert(maker->size);
    FakeBlock *block=malloc(sizeof(*block));assert(block);
    *block=(FakeBlock){.value=++created};++live;return block;
}
void dkMemBlockDestroy(DkMemBlock handle)
{
    FakeBlock *block=handle;
    assert(live && !block->pending);--live;free(block);
}
static DkMemBlock upload(GxmStagingBlock **active)
{
    GxmStagingBlock *node=gxm_staging_acquire(NULL,(DkDevice)1,DK_MEMBLOCK_ALIGNMENT,
        DkMemBlockFlags_Image|DkMemBlockFlags_CpuCached|DkMemBlockFlags_GpuCached);
    assert(node);node->next=*active;*active=node;return node->block;
}
static void complete(GxmStagingBlock *list)
{ for (;list;list=list->next) ((FakeBlock *)list->block)->pending=false; }
static DkImage image_for(DkMemBlock block)
{ return (DkImage){.unused=((FakeBlock *)block)->value}; }

int main(void)
{
    unsigned char backing[65], *source=backing+1;
    memset(backing,0x23,sizeof(backing));
    GxmTextureMipChain chain={.count=2,.source_size=64,.offsets={0,48},.levels={
        {.format=DkImageFormat_R8_Unorm,.width=4,.height=4,.pitch=4,.size=16,
         .source_type=1,.source_width=4,.source_height=4,.source_pitch=4,.source_size=16,.bytes_per_pixel=1},
        {.format=DkImageFormat_R8_Unorm,.width=2,.height=2,.pitch=2,.size=4,
         .source_type=1,.source_width=2,.source_height=2,.source_pitch=2,.source_size=4,.bytes_per_pixel=1}}};
    GxmTextureCache cache={.max_count=2,.max_bytes=65536},other={.max_count=2,.max_bytes=65536};
    GxmStagingBlock *active=NULL;
    DkImage result={.unused=0xdead};
    assert(!gxm_texture_cache_find(&cache,&chain,source,64,&result) && result.unused==0xdead);
    DkMemBlock a=upload(&active);DkImage ia=image_for(a);
    assert(gxm_texture_cache_store(&cache,&active,a,&chain,source,64,&ia));
    assert(!active && cache.count==1 && cache.bytes>64+DK_MEMBLOCK_ALIGNMENT);
    ((FakeBlock *)a)->pending=true;
    GxmStagingPool pool={.max_count=4,.max_bytes=65536};
    gxm_staging_retire(&pool,&active);assert(!pool.count && live==1);
    for (unsigned i=0;i<1000;++i)
        assert(gxm_texture_cache_find(&cache,&chain,source,64,&result) && result.unused==ia.unused);
    assert(created==1 && !active);
    assert(!gxm_texture_cache_find(&other,&chain,source,64,&result));
    /* Full contents, including mip gaps, and deliberately unaligned source. */
    for (unsigned i=0;i<64;++i) {
        source[i]^=1;assert(!gxm_texture_cache_find(&cache,&chain,source,64,&result));source[i]^=1;
    }
    GxmTextureMipChain changed=chain;
#define MISS(field) do { changed=chain;changed.field++; \
    assert(!gxm_texture_cache_find(&cache,&changed,source,64,&result)); } while (0)
    MISS(count);MISS(source_size);MISS(offsets[1]);MISS(levels[1].format);
    MISS(levels[1].swizzle[3]);MISS(levels[1].width);MISS(levels[1].height);
    MISS(levels[1].pitch);MISS(levels[1].size);MISS(levels[1].source_type);
    MISS(levels[1].source_width);MISS(levels[1].source_height);MISS(levels[1].source_pitch);
    MISS(levels[1].source_size);MISS(levels[1].bytes_per_pixel);MISS(levels[1].block_bytes);
    MISS(levels[1].yuv_format);MISS(levels[1].yuv_profile);
    MISS(levels[1].gamma_expand);
#undef MISS
    changed=chain;changed.count=GXM_TEXTURE_MAX_MIP_LEVELS+1;
    assert(!gxm_texture_cache_find(&cache,&changed,source,64,&result));
    changed=chain;changed.offsets[1]=UINT32_MAX;
    assert(!gxm_texture_cache_find(&cache,&changed,source,64,&result));
    assert(!gxm_texture_cache_find(&cache,&chain,source,63,&result));
    assert(!gxm_texture_cache_find(&cache,&chain,NULL,64,&result));

    source[51]=0x99;DkMemBlock b=upload(&active);DkImage ib=image_for(b);
    fail_snapshot=true;
    assert(!gxm_texture_cache_store(&cache,&active,b,&chain,source,64,&ib));
    assert(active->block==b && cache.count==1 && live==2);
    fail_snapshot=false;
    assert(gxm_texture_cache_store(&cache,&active,b,&chain,source,64,&ib));
    ((FakeBlock *)b)->pending=true;
    assert(!active && cache.count==2);
    assert(gxm_texture_cache_find(&cache,&chain,source,64,&result) && result.unused==ib.unused);
    /* Evict an image referenced by queued draws. Its immutable allocation must
     * stay alive on the deferred list, even under memory pressure. */
    source[0]=0x42;DkMemBlock c=upload(&active);DkImage ic=image_for(c);
    assert(gxm_texture_cache_store(&cache,&active,c,&chain,source,64,&ic));
    ((FakeBlock *)c)->pending=true;
    assert(cache.count==2 && active->block==a && !active->next && live==3);
    assert(((FakeBlock *)a)->value==ia.unused);
    complete(active);gxm_staging_retire(&pool,&active);
    assert(pool.count==1 && live==3);
    size_t old_bytes=cache.bytes;unsigned old_count=cache.count;
    DkMemBlock d=upload(&active);DkImage id=image_for(d);
    cache.max_bytes=1;
    assert(!gxm_texture_cache_store(&cache,&active,d,&chain,source,64,&id));
    assert(cache.bytes==old_bytes && cache.count==old_count && active->block==d);
    cache.max_bytes=65536;
    assert(!gxm_texture_cache_store(&cache,&active,c,&chain,source,64,&ic));
    assert(!gxm_texture_cache_find(&other,&chain,source,64,&result));
    gxm_texture_cache_clear(&cache,&active);
    assert(!cache.head && !cache.bytes && !cache.count && live==4);
    complete(active);gxm_staging_retire(&pool,&active);
    gxm_staging_pool_release(&pool);assert(!live);

    cache.max_count=64;cache.max_bytes=65536;
    a=upload(&active);ia=image_for(a);
    assert(gxm_texture_cache_store(&cache,&active,a,&chain,source,64,&ia));
    cache.max_bytes=cache.bytes;
    b=upload(&active);ib=image_for(b);source[1]++;
    assert(gxm_texture_cache_store(&cache,&active,b,&chain,source,64,&ib));
    assert(cache.count==1 && active->block==a);
    gxm_texture_cache_clear(&cache,&active);gxm_staging_retire(NULL,&active);assert(!live);
    puts("gxm_texture_cache: mutable/unaligned/mip identity, ownership, LRU/budget/OOM and deferred retirement PASS");
}
