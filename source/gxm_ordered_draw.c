#include "gxm/ordered_draw.h"
#include <psp2/kernel/error.h>
#include <stdbool.h>
#include <string.h>

int gxm_ordered_draw_plan(SceGxmPrimitiveType primitive, uint32_t count,
                          GxmOrderedDrawPlan *output)
{
    if (!output) return SCE_GXM_ERROR_INVALID_POINTER;
    GxmOrderedDrawPlan plan = {0};
    switch (primitive) {
    case SCE_GXM_PRIMITIVE_POINTS: plan.vertices = 1; break;
    case SCE_GXM_PRIMITIVE_LINES: plan.vertices = 2; break;
    case SCE_GXM_PRIMITIVE_TRIANGLES:
    case SCE_GXM_PRIMITIVE_TRIANGLE_EDGES: plan.vertices = 3; break;
    case SCE_GXM_PRIMITIVE_TRIANGLE_STRIP:
    case SCE_GXM_PRIMITIVE_TRIANGLE_FAN:
        plan.vertices = 3;
        plan.expand = 1;
        break;
    default: return SCE_GXM_ERROR_INVALID_VALUE;
    }
    plan.primitives = plan.expand ? (count >= 3 ? count - 2 : 0) : count / plan.vertices;
    if (plan.primitives > UINT32_MAX / plan.vertices)
        return SCE_GXM_ERROR_INVALID_VALUE;
    plan.expanded_indices = plan.primitives * plan.vertices;
    *output = plan;
    return 0;
}

static uint32_t index_at(const unsigned char *indices, uint32_t index, unsigned width)
{
    if (width == 2) {
        uint16_t value;
        memcpy(&value, indices + (size_t)index * 2, 2);
        return value;
    }
    uint32_t value;
    memcpy(&value, indices + (size_t)index * 4, 4);
    return value;
}

int gxm_ordered_draw_expand(const GxmOrderedDrawPlan *plan,
    SceGxmPrimitiveType primitive, SceGxmIndexFormat format,
    const void *indices, uint32_t count, uint32_t *output, size_t output_bytes)
{
    if (!plan) return SCE_GXM_ERROR_INVALID_POINTER;
    GxmOrderedDrawPlan expected;
    int ret = gxm_ordered_draw_plan(primitive, count, &expected);
    if (ret) return ret;
    if (plan->primitives != expected.primitives || plan->vertices != expected.vertices ||
        plan->expanded_indices != expected.expanded_indices || plan->expand != expected.expand ||
        !plan->expand) return SCE_GXM_ERROR_INVALID_VALUE;
    unsigned width;
    switch (format) {
    case SCE_GXM_INDEX_FORMAT_U16: width = 2; break;
    case SCE_GXM_INDEX_FORMAT_U32: width = 4; break;
    default: return SCE_GXM_ERROR_INVALID_VALUE;
    }
    if (!plan->primitives) return 0;
    if (!indices || !output) return SCE_GXM_ERROR_INVALID_POINTER;
    uint64_t required = (uint64_t)plan->expanded_indices * sizeof(uint32_t);
    if (count > SIZE_MAX / width || required > SIZE_MAX || output_bytes < required)
        return SCE_GXM_ERROR_INVALID_VALUE;
    uintptr_t in = (uintptr_t)indices, out = (uintptr_t)output;
    size_t in_bytes = (size_t)count * width;
    size_t out_bytes = (size_t)plan->expanded_indices * sizeof(uint32_t);
    if (in > UINTPTR_MAX - in_bytes || out > UINTPTR_MAX - out_bytes ||
        (in < out + out_bytes && out < in + in_bytes))
        return SCE_GXM_ERROR_INVALID_VALUE;
    if (out % _Alignof(uint32_t)) return SCE_GXM_ERROR_INVALID_ALIGNMENT;
    for (uint32_t p = 0; p < plan->primitives; ++p) {
        uint32_t a = primitive == SCE_GXM_PRIMITIVE_TRIANGLE_FAN ? 0 : p;
        uint32_t b = p + 1;
        if (primitive == SCE_GXM_PRIMITIVE_TRIANGLE_STRIP && (p & 1)) {
            a = p + 1;
            b = p;
        }
        output[3 * p] = index_at(indices, a, width);
        output[3 * p + 1] = index_at(indices, b, width);
        output[3 * p + 2] = index_at(indices, p + 2, width);
    }
    return 0;
}
