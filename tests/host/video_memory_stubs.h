#ifndef TEST_VIDEO_MEMORY_STUBS_H
#define TEST_VIDEO_MEMORY_STUBS_H
/* Normal typed-video unit tests own their malloc/static buffers directly.
 * Codec-pool ownership is exercised by codec_engine and legacy integration. */
#include "modules/SceCodecEngine.h"
#include "modules/SceSysmem.h"
SceCodecSpanResult SceCodecEngine_pin_span(const void *p,uint32_t n,SceCodecEngineLease *lease)
{(void)p;(void)n;(void)lease;return CODEC_SPAN_NOT_OWNED;}
bool SceCodecEngine_unpin_span(SceCodecEngineLease *lease){(void)lease;return false;}
bool SceSysmem_acquire_span(const void *p,uint32_t n,SceSysmemLease *lease)
{(void)p;(void)n;(void)lease;return false;}
bool SceSysmem_release_span(SceSysmemLease *lease){(void)lease;return false;}
#endif
