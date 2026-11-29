#ifndef VITA2HOS_AAC_DECODER_H
#define VITA2HOS_AAC_DECODER_H
#include <stdint.h>
/* Fixed-width ABI: FFmpeg is compiled with full-width enums, while the native
 * runtime uses short enums. Backend pointers remain private to the runtime. */
typedef struct V2hAac V2hAac;
typedef struct {uint32_t sample_rate,channels,is_adts,is_sbr;} V2hAacConfig;
typedef struct {uint32_t consumed,samples,channels,sample_rate;} V2hAacFrame;
#define V2H_AAC_OK UINT32_C(0)
#define V2H_AAC_INVALID UINT32_C(1)
#define V2H_AAC_UNSUPPORTED UINT32_C(2)
#define V2H_AAC_NOMEM UINT32_C(3)
#define V2H_AAC_BAD_STREAM UINT32_C(4)
#define V2H_AAC_LIMIT UINT32_C(5)
uint32_t v2h_aac_validate(const V2hAacConfig *config);
uint32_t v2h_aac_create(const V2hAacConfig *config,V2hAac **out);
void v2h_aac_destroy(V2hAac *decoder);
uint32_t v2h_aac_reset(V2hAac *decoder);
/* Decodes one access unit from an admitted byte span. The caller supplies
 * private scratch PCM (capacity in int16_t samples); publish it to the guest
 * only on success. Consumed bytes
 * come from the pinned codec callback, including for raw AAC without ADTS. */
uint32_t v2h_aac_decode(V2hAac *decoder,const void *data,uint32_t bytes,
    int16_t *pcm,uint32_t capacity,V2hAacFrame *frame,int32_t *internal_error);
#endif
