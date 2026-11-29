#include "mp4_avc.h"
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
    case 100:case 110:case 122:case 144:case 44:case 83:case 86:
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
