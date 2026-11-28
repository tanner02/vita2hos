#include <switch.h>
#include "module.h"
#include "log.h"

/* Remaining legacy unmap/codec-engine interfaces. Typed providers live in
 * SceVideodec.c and SceAudiodec.c. */

static Mutex codec_lock;
static int codec_next_memblock_id;

/* Unmap-memory initialization/query signatures are not established by the
 * public SDK header. Keep these entry points unavailable; no fake sizes or
 * successful initialization. The typed provider is in SceVideodec.c. */
EXPORT(SceVideodecUser,0x230A78FF,int,sceVideodecInitLibraryWithUnmapMem,
    uint32_t r0,uint32_t r1,uint32_t r2,uint32_t r3)
{
    (void)r0;(void)r1;(void)r2;(void)r3;
    return (int)0x8062080c;
}
EXPORT(SceVideodecUser,0x6731BB2D,int,sceVideodecQueryMemSize,
    uint32_t r0,uint32_t r1,uint32_t r2,uint32_t r3)
{
    (void)r0;(void)r1;(void)r2;(void)r3;
    return (int)0x8062080c;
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
