#ifndef VITA2HOS_MP4_BITS_H
#define VITA2HOS_MP4_BITS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* Internal bounded MSB reader. escaped removes validated H.264 EBSP escape
 * bytes; callers retain immutable input storage for the whole parse. */
typedef struct {
    const uint8_t *data;size_t size,position;
    uint8_t current,left,zeros;bool escaped,failed;
} Mp4Bits;
static inline bool mp4_bits_read(Mp4Bits *b,unsigned count,uint32_t *out)
{
    if(!b || !out || b->failed || count>32)return false;
    uint32_t value=0;
    for(unsigned i=0;i<count;++i) {
        if(!b->left) {
            if(b->position==b->size) {b->failed=true;return false;}
            uint8_t byte=b->data[b->position++];
            if(b->escaped && b->zeros==2) {
                if(byte==3) {
                    if(b->position==b->size || b->data[b->position]>3) {b->failed=true;return false;}
                    byte=b->data[b->position++];b->zeros=0;
                } else if(byte<3) {b->failed=true;return false;}
            }
            b->zeros=byte==0?(uint8_t)(b->zeros+1):0;b->current=byte;b->left=8;
        }
        --b->left;value=(value<<1)|((b->current>>b->left)&1u);
    }
    *out=value;return true;
}
static inline bool mp4_bits_ue(Mp4Bits *b,uint32_t *out)
{
    if(!out)return false;
    uint32_t bit,suffix;unsigned zeros=0;
    do {
        if(!mp4_bits_read(b,1,&bit))return false;
        if(!bit && ++zeros>31) {b->failed=true;return false;}
    } while(!bit);
    if(!mp4_bits_read(b,zeros,&suffix))return false;
    *out=((UINT32_C(1)<<zeros)-1)+suffix;return true;
}
static inline bool mp4_bits_se(Mp4Bits *b,int32_t *out)
{
    if(!out)return false;
    uint32_t value;if(!mp4_bits_ue(b,&value))return false;
    *out=(value&1)?(int32_t)(value/2+1):-(int32_t)(value/2);return true;
}
#endif
