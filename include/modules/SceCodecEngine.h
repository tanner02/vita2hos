#ifndef VITA2HOS_SCE_CODEC_ENGINE_H
#define VITA2HOS_SCE_CODEC_ENGINE_H
#include <psp2/types.h>
#include "codec_pool.h"
typedef struct CodecEnginePool CodecEnginePool;
typedef struct {
    CodecEnginePool *owner;
    CodecPoolLease allocation;
} SceCodecEngineLease;
typedef enum {
    CODEC_SPAN_NOT_OWNED,
    CODEC_SPAN_PINNED,
    CODEC_SPAN_INVALID
} SceCodecSpanResult;
int SceCodecEngine_init(void);
/* Retains every pool on failure; call after decoder/guest threads stop. */
int SceCodecEngine_finish(void);
SceUID sceCodecEngineOpenUnmapMemBlock(void *base,uint32_t size);
int sceCodecEngineCloseUnmapMemBlock(SceUID uid);
void *sceCodecEngineAllocMemoryFromUnmapMemBlock(SceUID uid,uint32_t size,uint32_t alignment);
int sceCodecEngineFreeMemoryFromUnmapMemBlock(SceUID uid,void *memory);
/* Internal move-only allocation pins. NOT_OWNED permits a caller to acquire
 * other backing ownership; INVALID must not fall back to an unpinned span. */
SceCodecSpanResult SceCodecEngine_pin_span(const void *address,uint32_t size,SceCodecEngineLease *lease);
bool SceCodecEngine_unpin_span(SceCodecEngineLease *lease);
#endif
