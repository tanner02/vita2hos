#ifndef V2H_UAM_OUTPUT_LAYOUT_H
#define V2H_UAM_OUTPUT_LAYOUT_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t control_size, code_size, data_offset, total_size;
} V2hUamOutputLayout;

/* DKSH offsets are 32-bit. Compute every aligned sum in 64 bits first.
 * Failure preserves output. The graphics shader header occupies 0x80 bytes. */
static inline bool v2h_uam_output_layout(uint32_t control, uint32_t prefix,
    uint32_t code, uint32_t data, V2hUamOutputLayout *output)
{
    if (!output || !control || (control & 255U) || (prefix != 0 && prefix != 128) || !code)
        return false;
    uint64_t code_aligned = ((uint64_t)prefix + code + 255U) & ~UINT64_C(255);
    uint64_t data_aligned = ((uint64_t)data + 255U) & ~UINT64_C(255);
    uint64_t total = control + code_aligned + data_aligned;
    if (total > UINT32_MAX) return false;
    V2hUamOutputLayout plan = {control, (uint32_t)(code_aligned + data_aligned),
                              (uint32_t)(control + code_aligned), (uint32_t)total};
    *output = plan;
    return true;
}
#endif
