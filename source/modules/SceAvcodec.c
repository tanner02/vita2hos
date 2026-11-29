#include <switch.h>
#include <inttypes.h>
#include <stdatomic.h>
#include "module.h"
#include "media_probe.h"

/* Remaining legacy video unmap interfaces. Codec-engine memory is implemented
 * in SceCodecEngine.c; typed video/audio providers have their own modules. */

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
