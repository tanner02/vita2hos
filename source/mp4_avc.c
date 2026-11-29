#include "mp4_avc.h"
#include "mp4_bits.h"
#include <string.h>

static uint16_t avc16(const uint8_t *p) { return (uint16_t)((unsigned)p[0]<<8|p[1]); }
static Mp4SampleResult avc_read(const Mp4Reader *r,const Mp4Box *b,uint64_t p,void *out,size_t n)
{
    if(p>b->payload_size || n>b->payload_size-p)return MP4_SAMPLE_INVALID;
    return r->read_at(r->context,b->payload_offset+p,out,n)?MP4_SAMPLE_OK:MP4_SAMPLE_IO_ERROR;
}
static Mp4SampleResult parameters(const Mp4Reader *r,const Mp4Box *b,uint64_t *position,unsigned count,unsigned type)
{
    for(unsigned i=0;i<count;++i) {
        uint8_t data[2]; Mp4SampleResult result=avc_read(r,b,*position,data,2);
        if(result!=MP4_SAMPLE_OK)return result;
        *position+=2; unsigned size=avc16(data);
        if(!size || size>b->payload_size-*position)return MP4_SAMPLE_INVALID;
        result=avc_read(r,b,*position,data,1); if(result!=MP4_SAMPLE_OK)return result;
        if((data[0]&0x80) || (data[0]&31)!=type)return MP4_SAMPLE_INVALID;
        *position+=size;
    }
    return MP4_SAMPLE_OK;
}
static bool extended_profile(unsigned profile)
{
    switch(profile) {
    case 100:case 110:case 122:case 144:case 244:case 44:case 83:case 86:
    case 118:case 128:case 138:case 139:case 134:case 135:return true;
    default:return false;
    }
}
Mp4SampleResult mp4_avc_config(const Mp4Reader *r,const Mp4Box *description,Mp4AvcConfig *out)
{
    if(!r || !r->read_at || !description || !out)return MP4_SAMPLE_INVALID;
    if(description->type!=MP4_FOURCC('a','v','c','1') && description->type!=MP4_FOURCC('a','v','c','3'))return MP4_SAMPLE_UNSUPPORTED;
    /* ISO visual sample entry: 78 bytes before codec-specific child boxes. */
    if(description->payload_size<78)return MP4_SAMPLE_INVALID;
    uint8_t visual[78]; Mp4SampleResult result=avc_read(r,description,0,visual,sizeof(visual));
    if(result!=MP4_SAMPLE_OK)return result;
    Mp4AvcConfig config={.width=avc16(visual+24),.height=avc16(visual+26),
        .in_band_parameters=description->type==MP4_FOURCC('a','v','c','3')};
    if(!config.width || !config.height)return MP4_SAMPLE_INVALID;
    Mp4BoxCursor cursor=mp4_box_children(description); cursor.position+=78;
    Mp4Box avcc={0}; bool found=false;
    for(unsigned steps=0;;++steps) {
        if(steps==65536)return MP4_SAMPLE_LIMIT;
        /* QuickTime permits a four-byte zero terminator after extensions. */
        if(cursor.end-cursor.position==4) {
            uint8_t tail[4];
            if(!r->read_at(r->context,cursor.position,tail,4))return MP4_SAMPLE_IO_ERROR;
            if(tail[0] || tail[1] || tail[2] || tail[3])return MP4_SAMPLE_INVALID;
            break;
        }
        Mp4Box b; Mp4BoxResult br=mp4_box_next(r,&cursor,&b);
        if(br==MP4_BOX_END)break;
        if(br==MP4_BOX_IO_ERROR)return MP4_SAMPLE_IO_ERROR;
        if(br!=MP4_BOX_OK)return MP4_SAMPLE_INVALID;
        if(b.type==MP4_FOURCC('a','v','c','C')) { if(found)return MP4_SAMPLE_INVALID; found=true; avcc=b; }
    }
    if(!found || avcc.payload_size<7)return MP4_SAMPLE_INVALID;
    if(avcc.payload_size>(1u<<20))return MP4_SAMPLE_LIMIT;
    uint8_t header[6]; result=avc_read(r,&avcc,0,header,6); if(result!=MP4_SAMPLE_OK)return result;
    if(header[0]!=1)return MP4_SAMPLE_UNSUPPORTED;
    if((header[4]&0xfc)!=0xfc || (header[5]&0xe0)!=0xe0)return MP4_SAMPLE_INVALID;
    config.profile=header[1]; config.compatibility=header[2]; config.level=header[3];
    config.nal_length_size=(header[4]&3)+1; config.sps_count=header[5]&31;
    if(config.nal_length_size==3)return MP4_SAMPLE_INVALID;
    uint64_t p=6; result=parameters(r,&avcc,&p,config.sps_count,7); if(result!=MP4_SAMPLE_OK)return result;
    result=avc_read(r,&avcc,p++,header,1); if(result!=MP4_SAMPLE_OK)return result;
    config.pps_count=header[0];
    result=parameters(r,&avcc,&p,config.pps_count,8); if(result!=MP4_SAMPLE_OK)return result;
    if(!config.in_band_parameters && (!config.sps_count || !config.pps_count))return MP4_SAMPLE_INVALID;
    if(p<avcc.payload_size) {
        if(!extended_profile(config.profile))return MP4_SAMPLE_UNSUPPORTED;
        uint8_t extra[4]; result=avc_read(r,&avcc,p,extra,4); if(result!=MP4_SAMPLE_OK)return result;
        if((extra[0]&0xfc)!=0xfc || (extra[1]&0xf8)!=0xf8 || (extra[2]&0xf8)!=0xf8)return MP4_SAMPLE_INVALID;
        config.extension_count=extra[3]; p+=4;
        result=parameters(r,&avcc,&p,config.extension_count,13); if(result!=MP4_SAMPLE_OK)return result;
    }
    if(p!=avcc.payload_size)return MP4_SAMPLE_INVALID;
    config.data_offset=avcc.payload_offset; config.data_size=(uint32_t)avcc.payload_size;
    *out=config; return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_avc_annexb(const void *input,size_t input_size,unsigned length_size,void *output,size_t capacity,size_t *written)
{
    if(!written || (!input && input_size) || (length_size!=1 && length_size!=2 && length_size!=4))return MP4_SAMPLE_INVALID;
    const uint8_t *src=input; size_t p=0,needed=0;
    while(p<input_size) {
        if(input_size-p<length_size)return MP4_SAMPLE_INVALID;
        uint32_t size=0; for(unsigned i=0;i<length_size;++i)size=size<<8|src[p++];
        if(!size || size>input_size-p || needed>SIZE_MAX-4 || size>SIZE_MAX-needed-4)return MP4_SAMPLE_INVALID;
        if(src[p]&0x80)return MP4_SAMPLE_INVALID;
        needed+=(size_t)size+4; p+=size;
    }
    if(!output) { *written=needed; return MP4_SAMPLE_OK; }
    if(needed>capacity)return MP4_SAMPLE_LIMIT;
    uintptr_t a=(uintptr_t)input,b=(uintptr_t)output;
    if(input_size>UINTPTR_MAX-a || needed>UINTPTR_MAX-b)return MP4_SAMPLE_INVALID;
    if(input_size && needed && a<b+needed && b<a+input_size)return MP4_SAMPLE_INVALID;
    uint8_t *dst=output; p=0; size_t q=0;
    while(p<input_size) {
        uint32_t size=0; for(unsigned i=0;i<length_size;++i)size=size<<8|src[p++];
        dst[q++]=0; dst[q++]=0; dst[q++]=0; dst[q++]=1;
        memcpy(dst+q,src+p,size); p+=size; q+=size;
    }
    *written=needed; return MP4_SAMPLE_OK;
}

Mp4SampleResult mp4_avc_parameter_prefix(const void *avcc,size_t size,void *output,size_t capacity,size_t *written)
{
    if(!avcc || !written || size<7 || size>(1u<<20))return MP4_SAMPLE_INVALID;
    const uint8_t *src=avcc;
    if(src[0]!=1)return MP4_SAMPLE_UNSUPPORTED;
    if((src[4]&0xfc)!=0xfc || (src[4]&3)==2 || (src[5]&0xe0)!=0xe0)return MP4_SAMPLE_INVALID;
    size_t p=6,needed=0;unsigned count=src[5]&31,sets=0;
    for(unsigned group=0;group<2;++group) {
        for(unsigned i=0;i<count;++i) {
            if(size-p<2)return MP4_SAMPLE_INVALID;
            unsigned n=avc16(src+p);p+=2;
            if(!n || n>size-p || (src[p]&0x80) || (src[p]&31)!=(group?8u:7u))return MP4_SAMPLE_INVALID;
            needed+=n+(sets?4:3);++sets;p+=n;
        }
        if(!group) {if(p==size)return MP4_SAMPLE_INVALID;count=src[p++];}
    }
    if(p<size) {
        if(!extended_profile(src[1]) || size-p<4)return MP4_SAMPLE_INVALID;
        if((src[p]&0xfc)!=0xfc || (src[p+1]&0xf8)!=0xf8 || (src[p+2]&0xf8)!=0xf8)return MP4_SAMPLE_INVALID;
        if(src[p+3])return MP4_SAMPLE_UNSUPPORTED;
        p+=4;
    }
    if(p!=size)return MP4_SAMPLE_INVALID;
    if(!output) {*written=needed;return MP4_SAMPLE_OK;}
    if(needed>capacity)return MP4_SAMPLE_LIMIT;
    uintptr_t a=(uintptr_t)avcc,b=(uintptr_t)output;
    if(size>UINTPTR_MAX-a || needed>UINTPTR_MAX-b || (needed && a<b+needed && b<a+size))return MP4_SAMPLE_INVALID;
    uint8_t *dst=output;size_t q=0;p=6;count=src[5]&31;sets=0;
    for(unsigned group=0;group<2;++group) {
        for(unsigned i=0;i<count;++i) {
            unsigned n=avc16(src+p);p+=2;
            dst[q++]=0;dst[q++]=0;if(sets++)dst[q++]=0;dst[q++]=1;
            memcpy(dst+q,src+p,n);q+=n;p+=n;
        }
        if(!group)count=src[p++];
    }
    *written=q;return MP4_SAMPLE_OK;
}

static bool sps_scaling(Mp4Bits *bits,unsigned count)
{
    int last=8,next=8;
    for(unsigned i=0;i<count;++i) {
        if(next) {
            int32_t delta;if(!mp4_bits_se(bits,&delta) || delta<-128 || delta>127)return false;
            next=(last+delta+256)%256;
        }
        if(next)last=next;
    }
    return true;
}
static bool sps_hrd(Mp4Bits *bits)
{
    uint32_t count,ignored;
    if(!mp4_bits_ue(bits,&count) || count>31 || !mp4_bits_read(bits,8,&ignored))return false;
    for(uint32_t i=0;i<=count;++i)
        if(!mp4_bits_ue(bits,&ignored) || !mp4_bits_ue(bits,&ignored) || !mp4_bits_read(bits,1,&ignored))return false;
    return mp4_bits_read(bits,20,&ignored);
}
Mp4SampleResult mp4_avc_sps(const void *nal,size_t size,Mp4AvcSps *out)
{
    if(!nal || !out || size<2)return MP4_SAMPLE_INVALID;
    if(size>(1u<<20))return MP4_SAMPLE_LIMIT;
    const uint8_t *data=nal;
    if((data[0]&0x80) || (data[0]&31)!=7 || !(data[0]&0x60))return MP4_SAMPLE_INVALID;
    Mp4Bits bits={.data=data+1,.size=size-1,.escaped=true};
    Mp4AvcSps info={.chroma_format=1,.bit_depth_luma=8,.bit_depth_chroma=8};
    uint32_t value,flag,order,width,height,separate=0;int32_t signed_value;
#define SPS_U(n,v) do {uint32_t item;if(!mp4_bits_read(&bits,(n),&item))return MP4_SAMPLE_INVALID;(v)=item;}while(0)
#define SPS_E(v) do {uint32_t item;if(!mp4_bits_ue(&bits,&item))return MP4_SAMPLE_INVALID;(v)=item;}while(0)
    SPS_U(8,info.profile);SPS_U(8,info.compatibility);SPS_U(8,info.level);SPS_E(value);
    if(value>31 || (info.compatibility&3))return MP4_SAMPLE_INVALID;
    info.id=(uint8_t)value;
    if(extended_profile(info.profile)) {
        SPS_E(value);if(value>3)return MP4_SAMPLE_INVALID;info.chroma_format=(uint8_t)value;
        if(value==3)SPS_U(1,separate);
        SPS_E(value);if(value>6)return MP4_SAMPLE_UNSUPPORTED;info.bit_depth_luma=(uint8_t)(8+value);
        SPS_E(value);if(value>6)return MP4_SAMPLE_UNSUPPORTED;info.bit_depth_chroma=(uint8_t)(8+value);
        SPS_U(1,value);SPS_U(1,flag);
        if(flag)for(unsigned i=0;i<(info.chroma_format==3?12u:8u);++i) {
            SPS_U(1,value);if(value && !sps_scaling(&bits,i<6?16:64))return MP4_SAMPLE_INVALID;
        }
    }
    SPS_E(value);if(value>12)return MP4_SAMPLE_INVALID;
    SPS_E(order);if(order>2)return MP4_SAMPLE_INVALID;
    if(!order) {SPS_E(value);if(value>12)return MP4_SAMPLE_INVALID;}
    else if(order==1) {
        SPS_U(1,value);
        if(!mp4_bits_se(&bits,&signed_value) || !mp4_bits_se(&bits,&signed_value))return MP4_SAMPLE_INVALID;
        SPS_E(value);if(value>255)return MP4_SAMPLE_LIMIT;
        for(uint32_t i=0;i<value;++i)if(!mp4_bits_se(&bits,&signed_value))return MP4_SAMPLE_INVALID;
    }
    SPS_E(info.max_ref_frames);if(info.max_ref_frames>16)return MP4_SAMPLE_UNSUPPORTED;
    SPS_U(1,value);SPS_E(width);SPS_E(height);SPS_U(1,info.frame_mbs_only);
    if(!info.frame_mbs_only)SPS_U(1,value);
    uint64_t wide=((uint64_t)width+1)*16,high=((uint64_t)height+1)*16*(info.frame_mbs_only?1:2);
    if(wide>UINT32_MAX || high>UINT32_MAX)return MP4_SAMPLE_LIMIT;
    info.coded_width=info.width=(uint32_t)wide;info.coded_height=info.height=(uint32_t)high;
    SPS_U(1,value);SPS_U(1,flag);
    if(flag) {
        uint32_t left,right,top,bottom;SPS_E(left);SPS_E(right);SPS_E(top);SPS_E(bottom);
        uint32_t chroma=separate?0:info.chroma_format;
        unsigned x=chroma==1 || chroma==2?2:1;
        unsigned y=(chroma==1?2u:1u)*(info.frame_mbs_only?1u:2u);
        uint64_t horizontal=((uint64_t)left+right)*x,vertical=((uint64_t)top+bottom)*y;
        if(horizontal>=wide || vertical>=high)return MP4_SAMPLE_INVALID;
        info.width-=(uint32_t)horizontal;info.height-=(uint32_t)vertical;
    }
    SPS_U(1,info.vui_present);
    if(info.vui_present) {
        info.vui_byte=(uint32_t)(bits.position+(bits.left?0:1));info.vui_bit=bits.left?(uint8_t)(8-bits.left):0;
        SPS_U(1,info.aspect_present);
        if(info.aspect_present) {
            static const uint16_t ratios[17][2]={{0,0},{1,1},{12,11},{10,11},{16,11},{40,33},{24,11},{20,11},
                {32,11},{80,33},{18,11},{15,11},{64,33},{160,99},{4,3},{3,2},{2,1}};
            SPS_U(8,value);
            if(value==255) {
                SPS_U(16,info.sar_num);SPS_U(16,info.sar_den);
                if(!info.sar_num || !info.sar_den)return MP4_SAMPLE_INVALID;
            } else {
                if(value>16)return MP4_SAMPLE_UNSUPPORTED;
                info.sar_num=ratios[value][0];info.sar_den=ratios[value][1];
            }
        }
        SPS_U(1,flag);if(flag)SPS_U(1,value);
        SPS_U(1,flag);
        if(flag) {SPS_U(4,value);SPS_U(1,flag);if(flag) {SPS_U(24,value);}}
        SPS_U(1,flag);if(flag) {SPS_E(value);if(value>5)return MP4_SAMPLE_INVALID;SPS_E(value);if(value>5)return MP4_SAMPLE_INVALID;}
        SPS_U(1,info.timing_present);
        if(info.timing_present) {
            SPS_U(32,info.num_units_in_tick);SPS_U(32,info.time_scale);SPS_U(1,info.fixed_frame_rate);
            if(!info.num_units_in_tick || !info.time_scale)return MP4_SAMPLE_INVALID;
        }
        uint32_t nal_hrd,vcl_hrd;SPS_U(1,nal_hrd);if(nal_hrd && !sps_hrd(&bits))return MP4_SAMPLE_INVALID;
        SPS_U(1,vcl_hrd);if(vcl_hrd && !sps_hrd(&bits))return MP4_SAMPLE_INVALID;
        if(nal_hrd || vcl_hrd)SPS_U(1,value);
        SPS_U(1,value);SPS_U(1,info.bitstream_restriction);
        if(info.bitstream_restriction) {
            SPS_U(1,value);
            for(unsigned i=0;i<4;++i) {SPS_E(value);if(value>16)return MP4_SAMPLE_INVALID;}
            SPS_E(info.num_reorder_frames);SPS_E(info.max_dec_frame_buffering);
            if(info.max_dec_frame_buffering>16 || info.num_reorder_frames>info.max_dec_frame_buffering ||
               info.max_ref_frames>info.max_dec_frame_buffering)return MP4_SAMPLE_INVALID;
        }
    }
    SPS_U(1,value);if(value!=1)return MP4_SAMPLE_INVALID;
    while(bits.left) {SPS_U(1,value);if(value)return MP4_SAMPLE_INVALID;}
    if(bits.position!=bits.size)return MP4_SAMPLE_INVALID;
    *out=info;return MP4_SAMPLE_OK;
#undef SPS_U
#undef SPS_E
}
