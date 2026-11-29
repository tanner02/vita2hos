#include <switch.h>
#include <inttypes.h>
#include <stdatomic.h>
#include "module.h"
#include "log.h"
#include "media_probe.h"

/* Remaining legacy unmap/codec-engine interfaces. Typed providers live in
 * SceVideodec.c and SceAudiodec.c. */

static Mutex codec_lock;
static int codec_next_memblock_id;

/* Per-process bounds, independent for the two unavailable exports. Arguments
 * are register observations, not a declaration of the unknown guest ABI. */
static atomic_uint legacy_records[2];
static int legacy_result(unsigned op,uint32_t r0,uint32_t r1,uint32_t r2,uint32_t r3,uintptr_t caller)
{
    const int result=(int)0x8062080c;
    if(media_probe_active()) {
        unsigned count=atomic_load_explicit(&legacy_records[op],memory_order_relaxed);
        while(count<4) {
            if(atomic_compare_exchange_weak_explicit(&legacy_records[op],&count,count+1,
                    memory_order_relaxed,memory_order_relaxed)) {
                media_probe_record("AVC_LEGACY_RESULT nid=0x%08x r0=0x%08" PRIx32
                    " r1=0x%08" PRIx32 " r2=0x%08" PRIx32 " r3=0x%08" PRIx32
                    " caller=0x%08" PRIxPTR " result=0x%08x",
                    op?0x6731bb2dU:0x230a78ffU,r0,r1,r2,r3,caller,(unsigned)result);
                break;
            }
        }
    }
    return result;
}

/* Unmap-memory initialization/query signatures are not established by the
 * public SDK header. Keep these entry points unavailable; no fake sizes or
 * successful initialization. The typed provider is in SceVideodec.c. */
EXPORT(SceVideodecUser,0x230A78FF,int,sceVideodecInitLibraryWithUnmapMem,
    uint32_t r0,uint32_t r1,uint32_t r2,uint32_t r3)
{
    return legacy_result(0,r0,r1,r2,r3,(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)));
}
EXPORT(SceVideodecUser,0x6731BB2D,int,sceVideodecQueryMemSize,
    uint32_t r0,uint32_t r1,uint32_t r2,uint32_t r3)
{
    return legacy_result(1,r0,r1,r2,r3,(uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)));
}

/* --- SceCodecEngineUser (0x469AB062) --- */

EXPORT(SceCodecEngineUser,0xF0B4C892,int,sceCodecEngineOpenUnmapMemBlock,void *base,unsigned int size,void *block)
{
    mutexLock(&codec_lock);
    int id=++codec_next_memblock_id;
    mutexUnlock(&codec_lock);
    LOG("sceCodecEngineOpenUnmapMemBlock base=%p size=0x%x -> block=%d",base,(unsigned)size,id);
    return id;
}

EXPORT(SceCodecEngineUser,0x95EA3B3E,int,sceCodecEngineCloseUnmapMemBlock,void *block)
{
    LOG("sceCodecEngineCloseUnmapMemBlock block=%p",block);
    return 0;
}

EXPORT(SceCodecEngineUser,0x1A3A53E5,void *,sceCodecEngineAllocMemoryFromUnmapMemBlock,void *block,unsigned int size,unsigned int flags)
{
    return NULL;
}

EXPORT(SceCodecEngineUser,0x6A31831D,int,sceCodecEngineFreeMemoryFromUnmapMemBlock,void *block,void *mem)
{
    return 0;
}


DECLARE_LIBRARY(SceCodecEngineUser,0x469AB062);
