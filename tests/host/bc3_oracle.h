#ifndef VITA2HOS_GXM_BC3_PROBE_ORACLE_H
#define VITA2HOS_GXM_BC3_PROBE_ORACLE_H

#include <stdint.h>
#include <stdbool.h>
#include <math.h>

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

static inline double v2h_bc3_probe_srgb_byte(double encoded_byte)
{
    double encoded=encoded_byte/255.0;
    double linear=encoded<=0.04045?encoded/12.92:pow((encoded+0.055)/1.055,2.4);
    return linear*255.0;
}

/* Bound the final RGBA8 byte using the BC1-5 interpolation tolerance from
 * D3D11.3 Functional Spec 19.5.2: 1/255 + 3% of endpoint range. The extra
 * half byte at each edge accounts for final round-to-nearest quantization. */
static inline void v2h_bc3_probe_component_interval_range(double ideal,double endpoint_range,
    bool srgb,uint8_t *minimum,uint8_t *maximum)
{
    /* sRGB conversion may add one encoded UNORM8 ULP before transfer. */
    double error=1.0+0.03*endpoint_range+(srgb?1.0:0.0);
    double low=ideal-error,high=ideal+error;
    if(low<0)low=0;
    if(high>255)high=255;
    if(srgb){low=v2h_bc3_probe_srgb_byte(low);high=v2h_bc3_probe_srgb_byte(high);}
    double quantized_low=ceil(low-0.5-1e-9),quantized_high=floor(high+0.5+1e-9);
    if(quantized_low<0)quantized_low=0;
    if(quantized_high>255)quantized_high=255;
    *minimum=(uint8_t)quantized_low;*maximum=(uint8_t)quantized_high;
}

static inline void v2h_bc3_probe_component_interval(double ideal,uint8_t endpoint0,
    uint8_t endpoint1,bool srgb,uint8_t *minimum,uint8_t *maximum)
{
    v2h_bc3_probe_component_interval_range(ideal,fabs((double)endpoint0-endpoint1),
        srgb,minimum,maximum);
}

static inline uint8_t v2h_bc3_probe_quantize(double value)
{
    double rounded=floor(value+0.5);
    if(rounded<0)rounded=0;
    if(rounded>255)rounded=255;
    return (uint8_t)rounded;
}

static inline bool v2h_bc3_probe_component_matches(uint8_t actual,double ideal,
    uint8_t endpoint0,uint8_t endpoint1,bool exact,bool srgb)
{
    double output_ideal=srgb?v2h_bc3_probe_srgb_byte(ideal):ideal;
    uint8_t reference=v2h_bc3_probe_quantize(output_ideal);
    if(exact||ideal==0.0||ideal==255.0)return actual==reference;
    uint8_t minimum,maximum;
    v2h_bc3_probe_component_interval(ideal,endpoint0,endpoint1,srgb,&minimum,&maximum);
    return actual>=minimum&&actual<=maximum;
}

static inline bool v2h_bc3_probe_component_matches_range(uint8_t actual,double ideal,
    double endpoint_range,bool exact,bool srgb)
{
    double output_ideal=srgb?v2h_bc3_probe_srgb_byte(ideal):ideal;
    uint8_t reference=v2h_bc3_probe_quantize(output_ideal);
    if(exact||ideal==0.0||ideal==255.0)return actual==reference;
    uint8_t minimum,maximum;
    v2h_bc3_probe_component_interval_range(ideal,endpoint_range,srgb,&minimum,&maximum);
    return actual>=minimum&&actual<=maximum;
}

/* Return the promoted-UNORM8 RGB palette reference and fractional BC3 alpha
 * reference plus per-component interpolation ranges. `exact` marks selectors
 * that must match after RGBA8 quantization, subject to sRGB conversion ULP. */
static inline void v2h_bc3_probe_reference_block(const uint8_t block[16],double rgba[64],
    uint8_t endpoint0[64],uint8_t endpoint1[64],double endpoint_range[64],uint8_t exact[64])
{
    uint8_t color0[3],color1[3];
    uint16_t raw0=v2h_bc3_probe_read_u16(block+8),raw1=v2h_bc3_probe_read_u16(block+10);
    v2h_bc3_probe_color(raw0,color0);v2h_bc3_probe_color(raw1,color1);
    uint8_t alpha0=block[0],alpha1=block[1];
    uint64_t alpha_indices=v2h_bc3_probe_read_u48(block+2);
    uint32_t color_indices=(uint32_t)block[12]|((uint32_t)block[13]<<8)|
        ((uint32_t)block[14]<<16)|((uint32_t)block[15]<<24);
    for(unsigned texel=0;texel<16;texel++) {
        unsigned ci=(color_indices>>(2U*texel))&3U;
        unsigned ai=(unsigned)(alpha_indices>>(3U*texel))&7U;
        unsigned denominator=1,weight0=0,weight1=0;
        bool alpha_exact=ai<2;
        if(ai==0){weight0=1;}
        else if(ai==1){weight1=1;}
        else if(alpha0>alpha1) {
            unsigned i=ai-1;denominator=7;weight0=7-i;weight1=i;
        } else if(ai<=5) {
            unsigned i=ai-1;denominator=5;weight0=5-i;weight1=i;
        } else {
            alpha_exact=1;denominator=1;
            if(ai==6)weight0=0;else weight1=255;
        }
        for(unsigned c=0;c<3;c++) {
            unsigned at=texel*4U+c;
            uint8_t e0=color0[c],e1=color1[c];
            unsigned bits=c==1?6U:5U;
            unsigned mask=(1U<<bits)-1U;
            unsigned shift=c==0?11U:(c==1?5U:0U);
            double original_range=fabs((double)((raw0>>shift)&mask)-(double)((raw1>>shift)&mask))*255.0/mask;
            endpoint0[at]=e0;endpoint1[at]=e1;
            endpoint_range[at]=fmax(original_range,fabs((double)e0-e1));
            exact[at]=(uint8_t)(ci<2);
            if(ci==0)rgba[at]=e0;
            else if(ci==1)rgba[at]=e1;
            else if(ci==2)rgba[at]=(2U*e0+e1)/3U;
            else rgba[at]=(e0+2U*e1)/3U;
        }
        unsigned at=texel*4U+3;
        endpoint0[at]=alpha0;endpoint1[at]=alpha1;
        endpoint_range[at]=fabs((double)alpha0-alpha1);exact[at]=(uint8_t)alpha_exact;
        if(ai==6&&alpha0<=alpha1)rgba[at]=0;
        else if(ai==7&&alpha0<=alpha1)rgba[at]=255;
        else if(ai==0)rgba[at]=alpha0;
        else if(ai==1)rgba[at]=alpha1;
        else rgba[at]=(weight0*(double)alpha0+weight1*(double)alpha1)/denominator;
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
