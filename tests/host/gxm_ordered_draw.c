#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../source/gxm_ordered_draw.c"

int main(void)
{
    GxmOrderedDrawPlan plan, saved;
    const SceGxmPrimitiveType kinds[] = {SCE_GXM_PRIMITIVE_POINTS,
        SCE_GXM_PRIMITIVE_LINES, SCE_GXM_PRIMITIVE_TRIANGLES,
        SCE_GXM_PRIMITIVE_TRIANGLE_EDGES, SCE_GXM_PRIMITIVE_TRIANGLE_STRIP,
        SCE_GXM_PRIMITIVE_TRIANGLE_FAN};
    for (unsigned k = 0; k < sizeof(kinds)/sizeof(kinds[0]); ++k) {
        for (uint32_t n = 0; n < 10; ++n) {
            assert(!gxm_ordered_draw_plan(kinds[k], n, &plan));
            uint32_t expected = k < 4 ? n / (k == 0 ? 1 : k == 1 ? 2 : 3) : n >= 3 ? n - 2 : 0;
            assert(plan.primitives == expected);
            assert(plan.vertices == (k == 0 ? 1 : k == 1 ? 2 : 3));
            assert(plan.expanded_indices == expected * plan.vertices);
            assert(plan.expand == (k >= 4));
        }
    }
    memset(&plan, 0xa5, sizeof(plan)); saved = plan;
    assert(gxm_ordered_draw_plan((SceGxmPrimitiveType)-1, 3, &plan));
    assert(!memcmp(&plan, &saved, sizeof(plan)));
    assert(gxm_ordered_draw_plan(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, UINT32_MAX, &plan));
    assert(!memcmp(&plan, &saved, sizeof(plan)));
    assert(!gxm_ordered_draw_plan(SCE_GXM_PRIMITIVE_POINTS, UINT32_MAX, &plan));
    assert(plan.primitives == UINT32_MAX);
    assert(!gxm_ordered_draw_plan(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, 5, &plan));
    const uint16_t small[] = {3,9,5,8,2};
    const uint32_t high[] = {65539,UINT32_MAX,65541,100000,65543};
    const uint32_t strip_positions[] = {0,1,2,2,1,3,2,3,4};
    const uint32_t fan_positions[] = {0,1,2,0,2,3,0,3,4};
    struct {uint32_t before, values[9], after;} guard;
    for (unsigned fan = 0; fan < 2; ++fan) {
        SceGxmPrimitiveType kind = fan ? SCE_GXM_PRIMITIVE_TRIANGLE_FAN : SCE_GXM_PRIMITIVE_TRIANGLE_STRIP;
        const uint32_t *positions = fan ? fan_positions : strip_positions;
        assert(!gxm_ordered_draw_plan(kind, 5, &plan));
        for (unsigned wide = 0; wide < 2; ++wide) {
            /* Deliberately unaligned input; reads must not assume CPU alignment. */
            unsigned char input[sizeof(high)+1];
            memcpy(input+1, wide ? (const void *)high : (const void *)small,
                   wide ? sizeof(high) : sizeof(small));
            memset(&guard, 0xa5, sizeof(guard));
            assert(!gxm_ordered_draw_expand(&plan, kind,
                wide ? SCE_GXM_INDEX_FORMAT_U32 : SCE_GXM_INDEX_FORMAT_U16,
                input+1, 5, guard.values, sizeof(guard.values)));
            for (unsigned i = 0; i < 9; ++i)
                assert(guard.values[i] == (wide ? high[positions[i]] : small[positions[i]]));
            assert(guard.before == 0xa5a5a5a5 && guard.after == 0xa5a5a5a5);
            /* Last provoking vertex remains p+2, including odd strip triangles. */
            for (unsigned p = 0; p < 3; ++p)
                assert(guard.values[3*p+2] == (wide ? high[p+2] : small[p+2]));
        }
    }
    memset(&guard, 0xa5, sizeof(guard));
    assert(gxm_ordered_draw_expand(&plan, SCE_GXM_PRIMITIVE_TRIANGLE_FAN,
        SCE_GXM_INDEX_FORMAT_U16, small, 5, guard.values, sizeof(guard.values)-1));
    assert(guard.values[0] == 0xa5a5a5a5);
    assert(gxm_ordered_draw_expand(&plan, SCE_GXM_PRIMITIVE_TRIANGLE_FAN,
        (SceGxmIndexFormat)-1, small, 5, guard.values, sizeof(guard.values)));
    assert(guard.values[0] == 0xa5a5a5a5);
    uint32_t overlap[9] = {1,2,3,4,5};
    assert(gxm_ordered_draw_expand(&plan, SCE_GXM_PRIMITIVE_TRIANGLE_FAN,
        SCE_GXM_INDEX_FORMAT_U32, overlap, 5, overlap, sizeof(overlap)));
    assert(overlap[0] == 1 && overlap[4] == 5);
    saved = plan; ++plan.primitives;
    assert(gxm_ordered_draw_expand(&plan, SCE_GXM_PRIMITIVE_TRIANGLE_FAN,
        SCE_GXM_INDEX_FORMAT_U16, small, 5, guard.values, sizeof(guard.values)));
    assert(guard.values[0] == 0xa5a5a5a5); plan = saved;
    assert(!gxm_ordered_draw_plan(SCE_GXM_PRIMITIVE_TRIANGLE_FAN, 2, &plan));
    assert(!gxm_ordered_draw_expand(&plan, SCE_GXM_PRIMITIVE_TRIANGLE_FAN,
        SCE_GXM_INDEX_FORMAT_U16, NULL, 2, NULL, 0));
    puts("ordered primitive planning/expansion PASS");
    return 0;
}
