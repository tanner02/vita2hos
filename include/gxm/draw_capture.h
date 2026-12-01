#ifndef GXM_DRAW_CAPTURE_H
#define GXM_DRAW_CAPTURE_H
#include <stdbool.h>
#include <stdint.h>
#include "gxm/uniform_layout.h"

#define GXM_DRAW_CAPTURE_METADATA_SIZE 2600U
typedef struct {
    uint32_t context,target,vertex_program,fragment_program;
    char vertex_identity[40],fragment_identity[40]; /* Zero or exact lower-case SHA1. */
    uint32_t blend[7],native_blend[6];
    uint32_t native_color[8],native_color_write[8],native_depth[8],native_rasterizer[8];
    uint32_t native_sizes[4],blend_enabled;
    uint32_t viewport[6],viewport_flags,width,height,front_disabled,back_disabled,two_sided;
    uint32_t used_textures,expected_textures,textures[32][4],texture_layouts[32][10],yuv_profiles[2];
    uint32_t stream_count,strides[16],index_sources[16];
    uint32_t scissor_count,scissors[4][4];
    GxmUniformLayout vertex_layout,fragment_layout;
} GxmDrawCaptureState;

bool gxm_draw_capture_active(void);
void gxm_draw_capture_hash_identity(const char *,char output[40]);
/* First occurrence of each metadata state only. Uniform values and draw counts
 * do not participate in deduplication. Captures are optional and never mutate
 * the supplied state or GPU-owned staging buffers. */
void gxm_draw_capture_record(const GxmDrawCaptureState *,const uint32_t call[5],
    const void *vertex,uint32_t vertex_size,const void *fragment,uint32_t fragment_size);
/* Sidecar input kinds: 1 vertex stream, 2 original index request, 3 vertex
 * common uniform, 4 fragment common uniform, 5 raw texture source (unit 0..31).
 * Sources must already be validated. Inputs are written as V2GXI002: each
 * stores at most 64 KiB except texture sources, which store at most 128 KiB;
 * size is the complete validated source span. */
typedef struct { uint32_t kind,unit,size; const void *data; } GxmDrawCaptureInput;
void gxm_draw_capture_record_inputs(const GxmDrawCaptureState *,const uint32_t call[5],
    const void *,uint32_t,const void *,uint32_t,const GxmDrawCaptureInput *,unsigned);

/* A color ticket is returned only when the opt-in flag matches the captured
 * fragment identity and the .draw/.inputs pair was newly written. The caller
 * owns its readback scratch until GPU idle, then passes the captured raw RGBA8
 * bytes to gxm_draw_capture_color_write. A ticket without a successful .color
 * write leaves an incomplete capture; .draw/.inputs alone never imply color.
 * scratch_bytes is the aligned scratch reservation for ONE phase; paired
 * tickets reserve two headers, payloads and scratch spans atomically. */
typedef struct {
    uint64_t epoch;
    uint32_t index,width,height,pitch,format,gamma,bytes;
    uint32_t phases; /* 1: before only; 3: before and after the same draw. */
} GxmDrawCaptureColor;
bool gxm_draw_capture_record_inputs_color(const GxmDrawCaptureState *,const uint32_t call[5],
    const void *,uint32_t,const void *,uint32_t,const GxmDrawCaptureInput *,unsigned,
    uint32_t pitch,uint32_t format,uint32_t gamma,uint32_t scratch_bytes,
    GxmDrawCaptureColor *out);
/* Call only after the caller has waited for GPU idle and owns `bytes`. */
bool gxm_draw_capture_color_write(const GxmDrawCaptureColor *,const void *bytes,
                                  uint32_t available);
/* Paired captures may also record the raw color after all draw primitives. */
bool gxm_draw_capture_color_after_write(const GxmDrawCaptureColor *,const void *bytes,
                                        uint32_t available);
#endif
