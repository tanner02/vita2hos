#ifndef VITA2HOS_VIDEO_FRAME_H
#define VITA2HOS_VIDEO_FRAME_H
#include "avc_decoder.h"
typedef struct {
    uint32_t format,pitch,width,height,alpha,coefficient;
    void *data;
    uint32_t capacity;
} V2hVideoOutput;
/* Packed YUV420 source, format numbers match the public Vita decoder formats.
 * Output pitch is in pixels; padding is preserved. Coefficient 0 uses decoded
 * matrix/range, 1/2 select limited 601/709, 3/4 select full 601/709.
 * Returns INVALID/LIMIT/UNSUPPORTED without writing any output on failure. */
uint32_t v2h_video_output_size(uint32_t format,uint32_t pitch,uint32_t height,uint32_t *size);
uint32_t v2h_video_frame(const V2hAvcFrame *frame,const void *yuv,uint32_t input_size,const V2hVideoOutput *output);
#endif
