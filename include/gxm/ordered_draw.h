#ifndef GXM_ORDERED_DRAW_H
#define GXM_ORDERED_DRAW_H
#include <stddef.h>
#include <stdint.h>
#include <psp2/gxm.h>

typedef struct {
    uint32_t primitives, vertices, expanded_indices;
    /* Lists/points use the original index buffer. Strips/fans expand to a
     * triangle list, preserving winding and the last provoking vertex. */
    unsigned expand;
} GxmOrderedDrawPlan;

int gxm_ordered_draw_plan(SceGxmPrimitiveType primitive, uint32_t count,
                          GxmOrderedDrawPlan *output);
/* Output is U32, distinct from input, and must hold expanded_indices words.
 * Failure preserves output. Neither input nor output is retained. */
int gxm_ordered_draw_expand(const GxmOrderedDrawPlan *plan,
    SceGxmPrimitiveType primitive, SceGxmIndexFormat format,
    const void *indices, uint32_t count, uint32_t *output, size_t output_bytes);
#endif
