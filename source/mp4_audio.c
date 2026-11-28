#include "mp4_audio.h"

static uint16_t audio16(const uint8_t *p) {return (uint16_t)((unsigned)p[0]<<8|p[1]);}
static uint32_t audio32(const uint8_t *p) {return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
typedef struct {const Mp4Reader *reader;unsigned budget;} AudioParser;
typedef struct {uint64_t position,end;} AudioRange;
static Mp4SampleResult audio_read(AudioParser *p,AudioRange *range,void *out,size_t size)
{
    if(range->position>range->end || size>range->end-range->position)return MP4_SAMPLE_INVALID;
    if(size && !p->reader->read_at(p->reader->context,range->position,out,size))return MP4_SAMPLE_IO_ERROR;
    range->position+=size;return MP4_SAMPLE_OK;
}
static Mp4SampleResult audio_skip(AudioRange *range,uint64_t size)
{
    if(range->position>range->end || size>range->end-range->position)return MP4_SAMPLE_INVALID;
    range->position+=size;return MP4_SAMPLE_OK;
}
static Mp4SampleResult descriptor(AudioParser *p,AudioRange *parent,uint8_t *tag,AudioRange *body)
{
    if(!p->budget)return MP4_SAMPLE_LIMIT;
    --p->budget;
    Mp4SampleResult result=audio_read(p,parent,tag,1);if(result!=MP4_SAMPLE_OK)return result;
    uint32_t size=0;
    for(unsigned i=0;i<4;++i) {
        uint8_t byte;result=audio_read(p,parent,&byte,1);if(result!=MP4_SAMPLE_OK)return result;
        size=(size<<7)|(byte&127);
        if(!(byte&128)) {
            if(size>parent->end-parent->position)return MP4_SAMPLE_INVALID;
            *body=(AudioRange){parent->position,parent->position+size};parent->position+=size;
            return MP4_SAMPLE_OK;
        }
    }
    return MP4_SAMPLE_INVALID;
}
static Mp4SampleResult decoder_config(AudioParser *p,AudioRange range,Mp4AudioConfig *config)
{
    uint8_t header[13];Mp4SampleResult result=audio_read(p,&range,header,sizeof(header));
    if(result!=MP4_SAMPLE_OK)return result;
    if(!(header[1]&1))return MP4_SAMPLE_INVALID;
    config->object_type=header[0];config->stream_type=header[1]>>2;config->upstream=!!(header[1]&2);
    if(config->stream_type!=5)return MP4_SAMPLE_UNSUPPORTED;
    config->decoder_buffer_size=(uint32_t)header[2]<<16|(uint32_t)header[3]<<8|header[4];
    config->max_bitrate=audio32(header+5);config->average_bitrate=audio32(header+9);
    bool found=false;
    while(range.position<range.end) {
        uint8_t tag;AudioRange body;result=descriptor(p,&range,&tag,&body);if(result!=MP4_SAMPLE_OK)return result;
        if(tag==5) {
            if(found || body.position==body.end)return MP4_SAMPLE_INVALID;
            found=true;config->data_offset=body.position;config->data_size=(uint32_t)(body.end-body.position);
        } else if(tag==3 || tag==4)return MP4_SAMPLE_INVALID;
    }
    return MP4_SAMPLE_OK;
}
static Mp4SampleResult elementary_stream(AudioParser *p,AudioRange range,Mp4AudioConfig *config)
{
    uint8_t header[3];Mp4SampleResult result=audio_read(p,&range,header,3);if(result!=MP4_SAMPLE_OK)return result;
    config->es_id=audio16(header);
    if(header[2]&128) {result=audio_skip(&range,2);if(result!=MP4_SAMPLE_OK)return result;}
    if(header[2]&64) {
        uint8_t size;result=audio_read(p,&range,&size,1);if(result!=MP4_SAMPLE_OK)return result;
        result=audio_skip(&range,size);if(result!=MP4_SAMPLE_OK)return result;
    }
    if(header[2]&32) {result=audio_skip(&range,2);if(result!=MP4_SAMPLE_OK)return result;}
    bool found=false;
    while(range.position<range.end) {
        uint8_t tag;AudioRange body;result=descriptor(p,&range,&tag,&body);if(result!=MP4_SAMPLE_OK)return result;
        if(tag==4) {
            if(found)return MP4_SAMPLE_INVALID;
            found=true;result=decoder_config(p,body,config);if(result!=MP4_SAMPLE_OK)return result;
        } else if(tag==3 || tag==5)return MP4_SAMPLE_INVALID;
    }
    return found?MP4_SAMPLE_OK:MP4_SAMPLE_INVALID;
}
Mp4SampleResult mp4_audio_config(const Mp4Reader *r,const Mp4Box *description,Mp4AudioConfig *out)
{
    if(!r || !r->read_at || !description || !out)return MP4_SAMPLE_INVALID;
    if(description->type!=MP4_FOURCC('m','p','4','a'))return MP4_SAMPLE_UNSUPPORTED;
    if(description->payload_offset>r->size || description->payload_size>r->size-description->payload_offset ||
        description->payload_size<28)return MP4_SAMPLE_INVALID;
    AudioParser parser={r,65536};AudioRange range={description->payload_offset,description->payload_offset+description->payload_size};
    uint8_t header[28];Mp4SampleResult result=audio_read(&parser,&range,header,sizeof(header));if(result!=MP4_SAMPLE_OK)return result;
    if(audio16(header+8))return MP4_SAMPLE_UNSUPPORTED;
    Mp4AudioConfig config={.channels=audio16(header+16),.sample_size=audio16(header+18),.sample_rate_fixed=audio32(header+24)};
    Mp4BoxCursor cursor=mp4_box_children(description);cursor.position+=28;
    Mp4Box esds={0};bool found=false;
    for(unsigned steps=0;;++steps) {
        if(steps==65536)return MP4_SAMPLE_LIMIT;
        if(cursor.end-cursor.position==4) {
            uint8_t tail[4];AudioRange end={cursor.position,cursor.end};result=audio_read(&parser,&end,tail,4);
            if(result!=MP4_SAMPLE_OK)return result;
            if(audio32(tail))return MP4_SAMPLE_INVALID;
            break;
        }
        Mp4Box b;Mp4BoxResult box=mp4_box_next(r,&cursor,&b);
        if(box==MP4_BOX_END)break;
        if(box==MP4_BOX_IO_ERROR)return MP4_SAMPLE_IO_ERROR;
        if(box!=MP4_BOX_OK)return MP4_SAMPLE_INVALID;
        if(b.type==MP4_FOURCC('e','s','d','s')) {if(found)return MP4_SAMPLE_INVALID;esds=b;found=true;}
        if(b.type==MP4_FOURCC('w','a','v','e'))return MP4_SAMPLE_UNSUPPORTED;
    }
    if(!found || esds.payload_size<4)return MP4_SAMPLE_INVALID;
    if(esds.payload_size>(1u<<20))return MP4_SAMPLE_LIMIT;
    range=(AudioRange){esds.payload_offset,esds.payload_offset+esds.payload_size};
    result=audio_read(&parser,&range,header,4);if(result!=MP4_SAMPLE_OK)return result;
    if(audio32(header))return MP4_SAMPLE_UNSUPPORTED;
    found=false;
    while(range.position<range.end) {
        uint8_t tag;AudioRange body;result=descriptor(&parser,&range,&tag,&body);if(result!=MP4_SAMPLE_OK)return result;
        if(tag==3) {
            if(found)return MP4_SAMPLE_INVALID;
            found=true;result=elementary_stream(&parser,body,&config);if(result!=MP4_SAMPLE_OK)return result;
        } else if(tag==4 || tag==5)return MP4_SAMPLE_INVALID;
    }
    if(!found)return MP4_SAMPLE_INVALID;
    *out=config;return MP4_SAMPLE_OK;
}
