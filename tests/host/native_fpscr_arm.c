/* Run on ARM or qemu-arm; verifies the actual assembly observer. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "native_fpscr.h"

int main(void)
{
    uint32_t original;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(original));
    const uint32_t controls=(3U<<22)|(1U<<24)|(1U<<25);
    for(unsigned rounding=0;rounding<4;++rounding)for(unsigned modes=0;modes<4;++modes) {
        uint32_t requested=(original&~controls)|(rounding<<22)|((modes&1)<<24)|((modes>>1)<<25);
        __asm__ volatile("vmsr fpscr, %0" :: "r"(requested) : "memory");
        uint32_t first=v2h_native_fpscr(),second=v2h_native_fpscr(),direct;
        __asm__ volatile("vmrs %0, fpscr" : "=r"(direct));
        assert(first==second && second==direct && (direct&controls)==(requested&controls));
    }
    __asm__ volatile("vmsr fpscr, %0" :: "r"(original) : "memory");
    assert(v2h_native_fpscr()==original);
    puts("PASS actual ARM FPSCR observer: 16 rounding/FZ/DN modes, no state change");
    return 0;
}
