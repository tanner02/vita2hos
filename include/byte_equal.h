#ifndef V2H_BYTE_EQUAL_H
#define V2H_BYTE_EQUAL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

/* Equality only, with no speculative end-of-buffer loads or alignment
 * requirement. The caller owns readable spans; concurrent mutation requires
 * the same external synchronization as any complete byte comparison. */
static inline bool v2h_bytes_equal(const void *left,const void *right,size_t size)
{
    const unsigned char *a=left,*b=right;
#if defined(__ARM_NEON)
    while(size>=64) {
        /* Hint only within the caller's readable span. Streaming comparisons
         * exceed L2 for large texture snapshots; uncached mappings may ignore
         * the hint. Equality still checks every byte below. */
        if(size>1024) {
            __builtin_prefetch(a+1024,0,0);
            __builtin_prefetch(b+1024,0,0);
        }
        uint8x16_t d0=veorq_u8(vld1q_u8(a),vld1q_u8(b));
        uint8x16_t d1=veorq_u8(vld1q_u8(a+16),vld1q_u8(b+16));
        uint8x16_t d2=veorq_u8(vld1q_u8(a+32),vld1q_u8(b+32));
        uint8x16_t d3=veorq_u8(vld1q_u8(a+48),vld1q_u8(b+48));
        uint64x2_t lanes=vreinterpretq_u64_u8(vorrq_u8(vorrq_u8(d0,d1),vorrq_u8(d2,d3)));
        if(vgetq_lane_u64(lanes,0)|vgetq_lane_u64(lanes,1))return false;
        a+=64;b+=64;size-=64;
    }
    while(size>=16) {
        uint64x2_t lanes=vreinterpretq_u64_u8(veorq_u8(vld1q_u8(a),vld1q_u8(b)));
        if(vgetq_lane_u64(lanes,0)|vgetq_lane_u64(lanes,1))return false;
        a+=16;b+=16;size-=16;
    }
#else
    while(size>=sizeof(uint64_t)) {
        uint64_t x,y;memcpy(&x,a,sizeof(x));memcpy(&y,b,sizeof(y));
        if(x!=y)return false;
        a+=sizeof(x);b+=sizeof(y);size-=sizeof(x);
    }
#endif
    while(size--)if(*a++!=*b++)return false;
    return true;
}
#endif
