#ifndef VITA2HOS_GXM_BC3_PROBE_ORACLE_H
#define VITA2HOS_GXM_BC3_PROBE_ORACLE_H

#include <stdint.h>

#define V2H_BC3_PROBE_WIDTH 16U
#define V2H_BC3_PROBE_HEIGHT 8U
#define V2H_BC3_PROBE_BLOCKS 8U
#define V2H_BC3_PROBE_BLOCK_BYTES 16U

static inline uint16_t v2h_bc3_probe_read_u16(const uint8_t *p)
{ return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8); }

static inline uint64_t v2h_bc3_probe_read_u48(const uint8_t *p)
{
    uint64_t value=0;
    for(unsigned i=0;i<6;i++)value|=(uint64_t)p[i]<<(8U*i);
    return value;
}

static inline void v2h_bc3_probe_write_u48(uint8_t *p,uint64_t value)
{ for(unsigned i=0;i<6;i++)p[i]=(uint8_t)(value>>(8U*i)); }

static inline void v2h_bc3_probe_color(uint16_t value,uint8_t out[3])
{
    unsigned r=(value>>11)&31U,g=(value>>5)&63U,b=value&31U;
    out[0]=(uint8_t)((r<<3)|(r>>2));
    out[1]=(uint8_t)((g<<2)|(g>>4));
    out[2]=(uint8_t)((b<<3)|(b>>2));
}

/* Independent BC3/DXT5 block decoder used to prepare and check the oracle. */
static inline void v2h_bc3_probe_decode_block(const uint8_t block[16],uint8_t rgba[64])
{
    uint8_t alpha[8]={block[0],block[1]};
    if(alpha[0]>alpha[1]) {
        for(unsigned i=1;i<=6;i++)
            alpha[i+1]=(uint8_t)(((7U-i)*alpha[0]+i*alpha[1])/7U);
    } else {
        for(unsigned i=1;i<=4;i++)
            alpha[i+1]=(uint8_t)(((5U-i)*alpha[0]+i*alpha[1])/5U);
        alpha[6]=0;alpha[7]=255;
    }
    uint64_t alpha_indices=v2h_bc3_probe_read_u48(block+2);
    uint8_t colors[4][3];
    uint16_t c0=v2h_bc3_probe_read_u16(block+8),c1=v2h_bc3_probe_read_u16(block+10);
    v2h_bc3_probe_color(c0,colors[0]);v2h_bc3_probe_color(c1,colors[1]);
    for(unsigned c=0;c<3;c++) {
        colors[2][c]=(uint8_t)((2U*colors[0][c]+colors[1][c])/3U);
        colors[3][c]=(uint8_t)((colors[0][c]+2U*colors[1][c])/3U);
    }
    uint32_t color_indices=(uint32_t)block[12]|((uint32_t)block[13]<<8)|
        ((uint32_t)block[14]<<16)|((uint32_t)block[15]<<24);
    for(unsigned texel=0;texel<16;texel++) {
        uint8_t *out=rgba+texel*4;
        unsigned ci=(color_indices>>(2U*texel))&3U;
        unsigned ai=(unsigned)(alpha_indices>>(3U*texel))&7U;
        out[0]=colors[ci][0];out[1]=colors[ci][1];out[2]=colors[ci][2];out[3]=alpha[ai];
    }
}

/* Eight deliberately distinct blocks: four per alpha endpoint ordering. */
static inline void v2h_bc3_probe_make_blocks(uint8_t blocks[V2H_BC3_PROBE_BLOCKS*16U])
{
    for(unsigned block=0;block<V2H_BC3_PROBE_BLOCKS;block++) {
        uint8_t *out=blocks+block*16U;
        unsigned low=13U+block*7U,high=222U-block*9U;
        out[0]=(uint8_t)((block&1U)?low:high);
        out[1]=(uint8_t)((block&1U)?high:low);
        uint64_t alpha_indices=0;
        uint32_t color_indices=0;
        for(unsigned texel=0;texel<16;texel++) {
            alpha_indices|=(uint64_t)((texel+block)&7U)<<(3U*texel);
            color_indices|=((texel+block)&3U)<<(2U*texel);
        }
        v2h_bc3_probe_write_u48(out+2,alpha_indices);
        uint16_t c0=(uint16_t)(((31U-block*2U)<<11)|((8U+block*5U)<<5)|(2U+block*3U));
        uint16_t c1=(uint16_t)(((3U+block*3U)<<11)|((55U-block*4U)<<5)|(29U-block*2U));
        out[8]=(uint8_t)c0;out[9]=(uint8_t)(c0>>8);
        out[10]=(uint8_t)c1;out[11]=(uint8_t)(c1>>8);
        for(unsigned byte=0;byte<4;byte++)out[12+byte]=(uint8_t)(color_indices>>(8U*byte));
    }
}

/* Convert row-major 4x2 blocks to the production swizzler's Morton order. */
static inline void v2h_bc3_probe_make_swizzled(const uint8_t row_major[V2H_BC3_PROBE_BLOCKS*16U],
    uint8_t swizzled[V2H_BC3_PROBE_BLOCKS*16U])
{
    for(unsigned y=0;y<2;y++)for(unsigned x=0;x<4;x++)
        for(unsigned byte=0;byte<16;byte++)
            swizzled[(2U*x+y)*16U+byte]=row_major[(y*4U+x)*16U+byte];
}

#endif
