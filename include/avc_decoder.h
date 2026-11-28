#ifndef VITA2HOS_AVC_DECODER_H
#define VITA2HOS_AVC_DECODER_H
#include <stdint.h>

/* Native provider interface, never a guest pointer/handle ABI. All public
 * fields/statuses are fixed-width; FFmpeg types and enums stay in its TU. */
typedef struct V2hAvc V2hAvc;
#define V2H_AVC_OK 0u
#define V2H_AVC_AGAIN 1u
#define V2H_AVC_END 2u
#define V2H_AVC_INVALID 3u
#define V2H_AVC_NOMEM 4u
#define V2H_AVC_UNSUPPORTED 5u
#define V2H_AVC_BAD_STREAM 6u
#define V2H_AVC_LIMIT 7u
#define V2H_AVC_STATE 8u
#define V2H_AVC_NO_TIMESTAMP INT64_MIN

typedef struct {
    uint32_t max_width,max_height;
    const uint8_t *extradata; /* optional Annex B or avcC, copied at create */
    uint32_t extradata_size;
} V2hAvcConfig;
typedef struct {
    int64_t pts;
    uint32_t width,height,size;
    uint32_t full_range,matrix,primaries,transfer;
} V2hAvcFrame;

/* Limits: geometry <=4096 per axis and 2^22 pixels; extradata <=1MiB;
 * compressed access unit <=16MiB. Output unchanged on creation failure.
 * All decoder calls across contexts serialize, including FFmpeg allocation
 * and destruction. Owners must quiesce same-handle users before destruction. */
uint32_t v2h_avc_create(const V2hAvcConfig *config,V2hAvc **out);
void v2h_avc_destroy(V2hAvc *decoder);
/* Complete access unit, copied and padded internally. AGAIN means unconsumed;
 * input after a successful drain returns STATE until reset.
 * Timestamp units are caller-defined; NO_TIMESTAMP is supported. */
uint32_t v2h_avc_send(V2hAvc *decoder,const void *packet,uint32_t size,int64_t pts,int64_t dts);
/* End input, then receive delayed pictures until END. Reset before new input. */
uint32_t v2h_avc_drain(V2hAvc *decoder);
uint32_t v2h_avc_reset(V2hAvc *decoder);
/* Receive/retain a picture. Repeated calls return identical metadata until
 * copy/reset; held output applies backpressure to send/drain. Output unchanged
 * on errors/AGAIN/END. Supports 8-bit planar YUV420; other formats report
 * UNSUPPORTED and require reset/destruction. */
uint32_t v2h_avc_frame(V2hAvc *decoder,V2hAvcFrame *out);
/* Copy Y, U, V with no stride padding: W*H + 2*ceil(W/2)*ceil(H/2).
 * Capacity failure preserves output and held picture. Success consumes it.
 * Destination must be caller-owned and separate from the decoder. */
uint32_t v2h_avc_copy(V2hAvc *decoder,void *output,uint32_t capacity);
#endif
