#ifndef GXM_PACKED_INPUT_H
#define GXM_PACKED_INPUT_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t register_offset; /* 32-bit primary-attribute registers. */
    uint32_t component_mask; /* Logical elements in this native vec4. */
} GxmPackedInputChunk;

/* Register-format native inputs flatten into vec4 chunks. A full chunk of
 * four 8/16/32-bit elements occupies 1/2/4 guest registers respectively.
 * Only live elements in the final chunk may overwrite the register bank. */
static inline bool gxm_packed_input_chunk(uint32_t elements,uint32_t element_bytes,
    uint32_t slot,GxmPackedInputChunk *result)
{
    if(!result || !elements || elements>64 ||
       (element_bytes!=1 && element_bytes!=2 && element_bytes!=4) ||
       slot>=(elements+3)/4)return false;
    uint32_t remaining=elements-slot*4;
    uint32_t count=remaining<4?remaining:4;
    GxmPackedInputChunk chunk={slot*element_bytes,(1U<<count)-1};
    *result=chunk;
    return true;
}
#endif
