#include "mp4_samples.h"

#define FCC(a,b,c,d) MP4_FOURCC(a,b,c,d)
#define ENTRY_LIMIT (1u<<22)
static uint32_t s32(const uint8_t *p) { return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3]; }
static uint64_t s64(const uint8_t *p) { return (uint64_t)s32(p)<<32|s32(p+4); }
static Mp4SampleResult read_bytes(const Mp4Reader *r,uint64_t p,void *data,size_t n)
{
    if(p>r->size || n>r->size-p) return MP4_SAMPLE_INVALID;
    return r->read_at(r->context,p,data,n)?MP4_SAMPLE_OK:MP4_SAMPLE_IO_ERROR;
}
static Mp4SampleResult child(const Mp4Reader *r,const Mp4Box *parent,uint32_t type,Mp4Box *out)
{
    Mp4BoxCursor c=mp4_box_children(parent); bool found=false;
    for(unsigned steps=0;steps<65536;++steps) {
        Mp4Box b; Mp4BoxResult result=mp4_box_next(r,&c,&b);
        if(result==MP4_BOX_END) return found?MP4_SAMPLE_OK:MP4_SAMPLE_INVALID;
        if(result==MP4_BOX_IO_ERROR) return MP4_SAMPLE_IO_ERROR;
        if(result!=MP4_BOX_OK) return MP4_SAMPLE_INVALID;
        if(b.type==type) { if(found)return MP4_SAMPLE_INVALID; found=true; *out=b; }
    }
    return MP4_SAMPLE_LIMIT;
}
static Mp4SampleResult entry(const Mp4Samples *s,Mp4Table t,uint32_t i,uint8_t *data)
{
    if(i>=t.count) return MP4_SAMPLE_INVALID;
    return read_bytes(&s->reader,t.offset+(uint64_t)i*t.stride,data,t.stride);
}
static Mp4SampleResult table(const Mp4Reader *r,const Mp4Box *b,uint32_t stride,bool ctts,Mp4Table *out)
{
    if(b->payload_size<8)return MP4_SAMPLE_INVALID;
    uint8_t data[8]; Mp4SampleResult result=read_bytes(r,b->payload_offset,data,8);
    if(result!=MP4_SAMPLE_OK)return result;
    if(s32(data)>(ctts?0x01000000u:0u) || (s32(data)&0xffffff))return MP4_SAMPLE_UNSUPPORTED;
    uint32_t count=s32(data+4);
    if(count>ENTRY_LIMIT)return MP4_SAMPLE_LIMIT;
    if(b->payload_size!=8+(uint64_t)count*stride)return MP4_SAMPLE_INVALID;
    *out=(Mp4Table){b->payload_offset+8,count,stride,data[0]}; return MP4_SAMPLE_OK;
}
static Mp4SampleResult descriptions(const Mp4Reader *r,const Mp4Box *minf,const Mp4Box *stsd,uint32_t *count)
{
    Mp4Box dinf,dref;
    Mp4SampleResult result=child(r,minf,FCC('d','i','n','f'),&dinf);
    if(result!=MP4_SAMPLE_OK)return result;
    result=child(r,&dinf,FCC('d','r','e','f'),&dref);
    if(result!=MP4_SAMPLE_OK)return result;
    if(dref.payload_size<8 || stsd->payload_size<8)return MP4_SAMPLE_INVALID;
    uint8_t header[8]; result=read_bytes(r,dref.payload_offset,header,8);
    if(result!=MP4_SAMPLE_OK)return result;
    if(s32(header))return MP4_SAMPLE_UNSUPPORTED;
    uint32_t refs=s32(header+4);
    if(refs>64)return MP4_SAMPLE_LIMIT;
    uint64_t local=0;
    Mp4BoxCursor c=mp4_box_children(&dref); c.position+=8;
    for(uint32_t i=0;i<refs;++i) {
        Mp4Box b; Mp4BoxResult br=mp4_box_next(r,&c,&b);
        if(br==MP4_BOX_IO_ERROR)return MP4_SAMPLE_IO_ERROR;
        if(br!=MP4_BOX_OK || b.payload_size<4)return MP4_SAMPLE_INVALID;
        result=read_bytes(r,b.payload_offset,header,4); if(result!=MP4_SAMPLE_OK)return result;
        if(b.type==FCC('u','r','l',' ') && s32(header)==1)local|=UINT64_C(1)<<i;
    }
    if(c.position!=c.end)return MP4_SAMPLE_INVALID;
    result=read_bytes(r,stsd->payload_offset,header,8); if(result!=MP4_SAMPLE_OK)return result;
    if(s32(header))return MP4_SAMPLE_UNSUPPORTED;
    *count=s32(header+4); if(*count>ENTRY_LIMIT)return MP4_SAMPLE_LIMIT;
    c=mp4_box_children(stsd); c.position+=8;
    for(uint32_t i=0;i<*count;++i) {
        Mp4Box b; Mp4BoxResult br=mp4_box_next(r,&c,&b);
        if(br==MP4_BOX_IO_ERROR)return MP4_SAMPLE_IO_ERROR;
        if(br!=MP4_BOX_OK || b.payload_size<8)return MP4_SAMPLE_INVALID;
        result=read_bytes(r,b.payload_offset,header,8); if(result!=MP4_SAMPLE_OK)return result;
        uint32_t ref=(uint32_t)header[6]<<8|header[7];
        if(!ref || ref>refs)return MP4_SAMPLE_INVALID;
        if(!(local&(UINT64_C(1)<<(ref-1))))return MP4_SAMPLE_UNSUPPORTED;
    }
    return c.position==c.end?MP4_SAMPLE_OK:MP4_SAMPLE_INVALID;
}
static Mp4SampleResult validate(Mp4Samples *s)
{
    uint8_t data[12]; uint64_t count=0;
    for(uint32_t i=0;i<s->timing.count;++i) {
        Mp4SampleResult result=entry(s,s->timing,i,data); if(result!=MP4_SAMPLE_OK)return result;
        if(!s32(data))return MP4_SAMPLE_INVALID;
        count+=s32(data); if(count>s->sample_count)return MP4_SAMPLE_INVALID;
    }
    if(count!=s->sample_count)return MP4_SAMPLE_INVALID;
    count=0;
    for(uint32_t i=0;i<s->composition.count;++i) {
        Mp4SampleResult result=entry(s,s->composition,i,data); if(result!=MP4_SAMPLE_OK)return result;
        if(!s32(data))return MP4_SAMPLE_INVALID;
        count+=s32(data); if(count>s->sample_count)return MP4_SAMPLE_INVALID;
    }
    if(s->composition.stride && count!=s->sample_count)return MP4_SAMPLE_INVALID;
    uint32_t previous=0;
    for(uint32_t i=0;i<s->sync.count;++i) {
        Mp4SampleResult result=entry(s,s->sync,i,data); if(result!=MP4_SAMPLE_OK)return result;
        uint32_t n=s32(data); if(n<=previous || n>s->sample_count)return MP4_SAMPLE_INVALID;
        previous=n;
    }
    uint32_t first=0,per=0; count=0;
    for(uint32_t i=0;i<s->mapping.count;++i) {
        Mp4SampleResult result=entry(s,s->mapping,i,data); if(result!=MP4_SAMPLE_OK)return result;
        uint32_t next=s32(data),n=s32(data+4),description=s32(data+8);
        if(!n || !description || description>s->description_count || next<=first || next>s->chunks.count || (!i && next!=1))return MP4_SAMPLE_INVALID;
        count+=(uint64_t)(next-first)*per;
        if(count>s->sample_count)return MP4_SAMPLE_INVALID;
        first=next; per=n;
    }
    if(first)count+=((uint64_t)s->chunks.count+1-first)*per;
    if(count!=s->sample_count || (!first && s->chunks.count))return MP4_SAMPLE_INVALID;
    return MP4_SAMPLE_OK;
}
static Mp4SampleResult open_samples(const Mp4Reader *r,const Mp4Track *track,Mp4Samples *out,
                                   bool provider)
{
    if(!r || !r->read_at || !track || !out)return MP4_SAMPLE_INVALID;
    Mp4Samples s={.reader=*r}; Mp4Box mdia,minf,stbl,stsd={0};
    Mp4SampleResult result=child(r,&track->container,FCC('m','d','i','a'),&mdia);
    if(result!=MP4_SAMPLE_OK)return result;
    result=child(r,&mdia,FCC('m','i','n','f'),&minf); if(result!=MP4_SAMPLE_OK)return result;
    result=child(r,&minf,FCC('s','t','b','l'),&stbl); if(result!=MP4_SAMPLE_OK)return result;
    Mp4BoxCursor c=mp4_box_children(&stbl); unsigned seen=0;
    for(unsigned steps=0;;++steps) {
        if(steps==65536)return MP4_SAMPLE_LIMIT;
        Mp4Box b; Mp4BoxResult br=mp4_box_next(r,&c,&b);
        if(br==MP4_BOX_END)break;
        if(br==MP4_BOX_IO_ERROR)return MP4_SAMPLE_IO_ERROR;
        if(br!=MP4_BOX_OK)return MP4_SAMPLE_INVALID;
        unsigned bit=0;
        if(b.type==FCC('s','t','s','d')) { bit=1; stsd=b; }
        else if(b.type==FCC('s','t','s','c')) { bit=2; result=table(r,&b,12,false,&s.mapping); }
        else if(b.type==FCC('s','t','t','s')) { bit=4; result=table(r,&b,8,false,&s.timing); }
        else if(b.type==FCC('c','t','t','s')) { bit=8; result=table(r,&b,8,true,&s.composition); }
        else if(b.type==FCC('s','t','s','s')) { bit=16; s.has_sync=true; result=table(r,&b,4,false,&s.sync); }
        else if(b.type==FCC('s','t','c','o') || b.type==FCC('c','o','6','4')) { bit=32; result=table(r,&b,b.type==FCC('c','o','6','4')?8:4,false,&s.chunks); }
        else if(b.type==FCC('s','t','s','z') || b.type==FCC('s','t','z','2')) {
            bit=64; uint8_t data[12];
            if(b.payload_size<12)return MP4_SAMPLE_INVALID;
            result=read_bytes(r,b.payload_offset,data,12); if(result!=MP4_SAMPLE_OK)return result;
            if(s32(data))return MP4_SAMPLE_UNSUPPORTED;
            s.sample_count=s32(data+8); if(s.sample_count>ENTRY_LIMIT)return MP4_SAMPLE_LIMIT;
            uint64_t bytes;
            if(b.type==FCC('s','t','s','z')) {
                s.constant_size=s32(data+4); bytes=s.constant_size?0:(uint64_t)s.sample_count*4;
                s.sizes=(Mp4Table){b.payload_offset+12,s.sample_count,4,0};
            } else {
                if(data[4] || data[5] || data[6])return MP4_SAMPLE_INVALID;
                s.compact_bits=data[7];
                if(s.compact_bits!=4 && s.compact_bits!=8 && s.compact_bits!=16)return MP4_SAMPLE_UNSUPPORTED;
                bytes=((uint64_t)s.sample_count*s.compact_bits+7)/8;
                s.sizes=(Mp4Table){b.payload_offset+12,s.sample_count,0,0};
            }
            if(b.payload_size!=12+bytes)return MP4_SAMPLE_INVALID;
        }
        if(result!=MP4_SAMPLE_OK)return result;
        if(bit&seen)return MP4_SAMPLE_INVALID;
        seen|=bit;
    }
    if((seen&103)!=103)return MP4_SAMPLE_INVALID; /* stsd/stsc/stts/chunks/sizes */
    result=descriptions(r,&minf,&stsd,&s.description_count); if(result!=MP4_SAMPLE_OK)return result;
    s.descriptions=stsd;
    result=validate(&s); if(result!=MP4_SAMPLE_OK)return result;
    if(provider) {
        /* The guest provider indexes samples from their tables without a
         * second top-level scan for mdat. Replacement readers can represent
         * a movie inside a larger containing file. Keep checked sample ranges
         * within the advertised reader, with actual I/O errors propagated. */
        s.media_count=1;s.media[0]=(Mp4MediaRange){0,r->size};
        *out=s;return MP4_SAMPLE_OK;
    }
    c=mp4_box_root(r);
    for(unsigned steps=0;;++steps) {
        if(steps==65536)return MP4_SAMPLE_LIMIT;
        Mp4Box b; Mp4BoxResult br=mp4_box_next(r,&c,&b);
        if(br==MP4_BOX_END)break;
        if(br==MP4_BOX_IO_ERROR)return MP4_SAMPLE_IO_ERROR;
        if(br!=MP4_BOX_OK)return MP4_SAMPLE_INVALID;
        if(b.type==FCC('m','o','o','f'))return MP4_SAMPLE_UNSUPPORTED;
        if(b.type==FCC('m','d','a','t')) {
            if(s.media_count==64)return MP4_SAMPLE_LIMIT;
            s.media[s.media_count++]=(Mp4MediaRange){b.payload_offset,b.offset+b.size};
        }
    }
    if(s.sample_count && !s.media_count)return MP4_SAMPLE_INVALID;
    *out=s; return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_samples_open(const Mp4Reader *r,const Mp4Track *track,Mp4Samples *out)
{ return open_samples(r,track,out,false); }
Mp4SampleResult mp4_samples_open_provider(const Mp4Reader *r,const Mp4Track *track,Mp4Samples *out)
{ return open_samples(r,track,out,true); }
Mp4SampleResult mp4_sample_description(const Mp4Samples *s,uint32_t index,Mp4Box *out)
{
    if(!s || !out || !index || index>s->description_count)return MP4_SAMPLE_INVALID;
    Mp4BoxCursor c=mp4_box_children(&s->descriptions); c.position+=8;
    for(uint32_t i=1;i<=index;++i) {
        Mp4Box b; Mp4BoxResult result=mp4_box_next(&s->reader,&c,&b);
        if(result==MP4_BOX_IO_ERROR)return MP4_SAMPLE_IO_ERROR;
        if(result!=MP4_BOX_OK)return MP4_SAMPLE_INVALID;
        if(i==index) { *out=b; return MP4_SAMPLE_OK; }
    }
    return MP4_SAMPLE_INVALID;
}
static Mp4SampleResult size_at(const Mp4Samples *s,uint32_t i,uint32_t *size)
{
    if(s->constant_size) { *size=s->constant_size; return MP4_SAMPLE_OK; }
    uint8_t data[4]; uint64_t p=s->sizes.offset; size_t n=4;
    if(s->compact_bits) { p+=(uint64_t)i*s->compact_bits/8; n=s->compact_bits==16?2:1; }
    else p+=(uint64_t)i*4;
    Mp4SampleResult result=read_bytes(&s->reader,p,data,n); if(result!=MP4_SAMPLE_OK)return result;
    if(s->compact_bits==4)*size=i&1?data[0]&15:data[0]>>4;
    else if(s->compact_bits==8)*size=data[0];
    else if(s->compact_bits==16)*size=(uint32_t)data[0]<<8|data[1];
    else *size=s32(data);
    return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_sample_next(const Mp4Samples *s,Mp4SampleCursor *cursor,Mp4Sample *out)
{
    if(!s || !cursor || !out || !s->reader.read_at)return MP4_SAMPLE_INVALID;
    if(cursor->index>=s->sample_count)return MP4_SAMPLE_END;
    Mp4SampleCursor c=*cursor; Mp4Sample sample={0}; uint8_t data[12]; Mp4SampleResult result;
    if(!c.chunk_left) {
        ++c.chunk;
        if(!c.chunk_samples || c.chunk==c.next_change) {
            if(c.chunk_samples)++c.mapping_index;
            result=entry(s,s->mapping,c.mapping_index,data); if(result!=MP4_SAMPLE_OK)return result;
            c.chunk_samples=s32(data+4); c.description=s32(data+8);
            c.next_change=UINT64_MAX;
            if(c.mapping_index+1<s->mapping.count) {
                result=entry(s,s->mapping,c.mapping_index+1,data); if(result!=MP4_SAMPLE_OK)return result;
                c.next_change=s32(data);
            }
        }
        result=entry(s,s->chunks,c.chunk-1,data); if(result!=MP4_SAMPLE_OK)return result;
        c.offset=s->chunks.stride==8?s64(data):s32(data); c.chunk_left=c.chunk_samples;
    }
    if(!c.timing_left) {
        result=entry(s,s->timing,c.timing_index++,data); if(result!=MP4_SAMPLE_OK)return result;
        c.timing_left=s32(data); c.delta=s32(data+4);
    }
    if(s->composition.stride && !c.composition_left) {
        result=entry(s,s->composition,c.composition_index++,data); if(result!=MP4_SAMPLE_OK)return result;
        c.composition_left=s32(data); uint32_t v=s32(data+4);
        c.composition_offset=s->composition.version && v>=0x80000000u?(int64_t)v-INT64_C(4294967296):v;
    }
    result=size_at(s,c.index,&sample.size); if(result!=MP4_SAMPLE_OK)return result;
    bool inside=false;
    for(unsigned i=0;i<s->media_count;++i)
        if(c.offset>=s->media[i].begin && c.offset<=s->media[i].end && sample.size<=s->media[i].end-c.offset)inside=true;
    if(!inside || c.dts>INT64_MAX || (c.composition_offset>0 && c.dts>(uint64_t)(INT64_MAX-c.composition_offset)))return MP4_SAMPLE_INVALID;
    sample.offset=c.offset; sample.dts=c.dts; sample.pts=(int64_t)c.dts+c.composition_offset;
    sample.duration=c.delta; sample.description_index=c.description; sample.sync=!s->has_sync;
    if(s->has_sync && c.sync_index<s->sync.count) {
        if(!c.next_sync) { result=entry(s,s->sync,c.sync_index,data); if(result!=MP4_SAMPLE_OK)return result; c.next_sync=s32(data); }
        if(c.next_sync==c.index+1) { sample.sync=true; ++c.sync_index; c.next_sync=0; }
    }
    ++c.index; --c.chunk_left; --c.timing_left;
    if(s->composition.stride)--c.composition_left;
    c.offset+=sample.size; c.dts+=c.delta;
    *cursor=c; *out=sample; return MP4_SAMPLE_OK;
}
static Mp4SampleResult prefix_sizes(const Mp4Samples *s,uint32_t first,uint32_t count,uint64_t *out)
{
    if(s->constant_size) {*out=(uint64_t)count*s->constant_size;return MP4_SAMPLE_OK;}
    uint64_t total=0;unsigned bits=s->compact_bits?s->compact_bits:32;
    while(count) {
        uint32_t take=count>64?64:count;unsigned phase=bits==4?(first&1):0;
        uint8_t data[256];size_t bytes=((size_t)take*bits+phase*4+7)/8;
        Mp4SampleResult result=read_bytes(&s->reader,s->sizes.offset+(uint64_t)first*bits/8,data,bytes);
        if(result!=MP4_SAMPLE_OK)return result;
        for(uint32_t i=0;i<take;++i) {
            if(bits==4)total+=((i+phase)&1)?data[(i+phase)/2]&15:data[(i+phase)/2]>>4;
            else if(bits==8)total+=data[i];
            else if(bits==16)total+=(uint32_t)data[i*2]<<8|data[i*2+1];
            else total+=s32(data+i*4);
        }
        first+=take;count-=take;
    }
    *out=total;return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_sample_find_sync(const Mp4Samples *s,uint32_t index,Mp4SyncDirection direction,uint32_t *out)
{
    if(!s || !out || !s->reader.read_at || index>s->sample_count ||
       (unsigned)direction>MP4_SYNC_AFTER)return MP4_SAMPLE_INVALID;
    bool forward=direction==MP4_SYNC_AT_OR_AFTER || direction==MP4_SYNC_AFTER;
    bool inclusive=direction==MP4_SYNC_AT_OR_AFTER || direction==MP4_SYNC_AT_OR_BEFORE;
    if(!s->has_sync) {
        if(!s->sample_count)return MP4_SAMPLE_END;
        uint32_t selected=index;
        if(forward) {
            if(!inclusive && selected<s->sample_count)++selected;
            if(selected>=s->sample_count)return MP4_SAMPLE_END;
        } else {
            if(!inclusive) {if(!selected)return MP4_SAMPLE_END;--selected;}
            if(selected>=s->sample_count)selected=s->sample_count-1;
        }
        *out=selected;return MP4_SAMPLE_OK;
    }
    uint32_t low=0,high=s->sync.count;uint8_t data[4];
    while(low<high) {
        uint32_t mid=low+(high-low)/2;Mp4SampleResult result=entry(s,s->sync,mid,data);
        if(result!=MP4_SAMPLE_OK)return result;
        uint32_t candidate=s32(data)-1;
        bool skip=forward?(candidate<index || (!inclusive && candidate==index)):
                          (candidate<index || (inclusive && candidate==index));
        if(skip)low=mid+1;else high=mid;
    }
    if(forward?low==s->sync.count:!low)return MP4_SAMPLE_END;
    Mp4SampleResult result=entry(s,s->sync,forward?low:low-1,data);if(result!=MP4_SAMPLE_OK)return result;
    *out=s32(data)-1;return MP4_SAMPLE_OK;
}
static Mp4SampleResult cursor_at(const Mp4Samples *s,uint32_t index,Mp4SampleCursor *out)
{
    Mp4SampleCursor c={.index=index};uint8_t data[12];uint32_t base=0;uint64_t dts=0;
    for(uint32_t i=0;i<s->timing.count;++i) {
        Mp4SampleResult result=entry(s,s->timing,i,data);if(result!=MP4_SAMPLE_OK)return result;
        uint32_t count=s32(data),delta=s32(data+4);
        if(index-base<count) {
            c.timing_index=i+1;c.timing_left=count-(index-base);c.delta=delta;c.dts=dts+(uint64_t)(index-base)*delta;break;
        }
        base+=count;dts+=(uint64_t)count*delta;
    }
    if(!c.timing_left)return MP4_SAMPLE_INVALID;
    base=0;
    for(uint32_t i=0;i<s->mapping.count;++i) {
        Mp4SampleResult result=entry(s,s->mapping,i,data);if(result!=MP4_SAMPLE_OK)return result;
        uint32_t first=s32(data),per=s32(data+4),description=s32(data+8),next=s->chunks.count+1;
        if(i+1<s->mapping.count) {result=entry(s,s->mapping,i+1,data);if(result!=MP4_SAMPLE_OK)return result;next=s32(data);}
        uint64_t count=(uint64_t)(next-first)*per;
        if(index-base<count) {
            uint32_t relative=index-base,within=relative%per;
            c.chunk=first+relative/per;c.chunk_samples=per;c.chunk_left=per-within;c.description=description;
            c.mapping_index=i;c.next_change=i+1<s->mapping.count?next:UINT64_MAX;
            result=entry(s,s->chunks,c.chunk-1,data);if(result!=MP4_SAMPLE_OK)return result;
            uint64_t offset=s->chunks.stride==8?s64(data):s32(data),prefix;
            result=prefix_sizes(s,index-within,within,&prefix);if(result!=MP4_SAMPLE_OK)return result;
            if(prefix>UINT64_MAX-offset)return MP4_SAMPLE_INVALID;
            c.offset=offset+prefix;break;
        }
        base+=(uint32_t)count;
    }
    if(!c.chunk_left)return MP4_SAMPLE_INVALID;
    base=0;
    for(uint32_t i=0;i<s->composition.count;++i) {
        Mp4SampleResult result=entry(s,s->composition,i,data);if(result!=MP4_SAMPLE_OK)return result;
        uint32_t count=s32(data);
        if(index-base<count) {
            uint32_t v=s32(data+4);c.composition_index=i+1;c.composition_left=count-(index-base);
            c.composition_offset=s->composition.version && v>=UINT32_C(0x80000000)?(int64_t)v-INT64_C(4294967296):v;break;
        }
        base+=count;
    }
    if(s->has_sync) {
        uint32_t low=0,high=s->sync.count;
        while(low<high) {
            uint32_t mid=low+(high-low)/2;Mp4SampleResult result=entry(s,s->sync,mid,data);if(result!=MP4_SAMPLE_OK)return result;
            if(s32(data)<index+1)low=mid+1;else high=mid;
        }
        c.sync_index=low;
    }
    *out=c;return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_sample_seek_index(const Mp4Samples *s,uint32_t index,Mp4SampleCursor *out,Mp4Sample *preview)
{
    if(!s || !out || !preview || !s->reader.read_at)return MP4_SAMPLE_INVALID;
    if(index>=s->sample_count)return MP4_SAMPLE_END;
    Mp4SampleCursor cursor;Mp4SampleResult result=cursor_at(s,index,&cursor);if(result!=MP4_SAMPLE_OK)return result;
    Mp4SampleCursor after=cursor;Mp4Sample sample;
    result=mp4_sample_next(s,&after,&sample);if(result!=MP4_SAMPLE_OK)return result;
    *out=cursor;*preview=sample;return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_sample_time_next(const Mp4Samples *s,Mp4TimeCursor *cursor,Mp4SampleTime *out)
{
    if(!s || !cursor || !out || !s->reader.read_at)return MP4_SAMPLE_INVALID;
    if(cursor->index>=s->sample_count)return MP4_SAMPLE_END;
    Mp4TimeCursor c=*cursor;uint8_t data[8];
    if(!c.timing_left) {
        Mp4SampleResult result=entry(s,s->timing,c.timing_index++,data);if(result!=MP4_SAMPLE_OK)return result;
        c.timing_left=s32(data);c.delta=s32(data+4);
    }
    if(s->composition.stride && !c.composition_left) {
        Mp4SampleResult result=entry(s,s->composition,c.composition_index++,data);if(result!=MP4_SAMPLE_OK)return result;
        c.composition_left=s32(data);uint32_t value=s32(data+4);
        c.composition_offset=s->composition.version && value>=UINT32_C(0x80000000)?(int64_t)value-INT64_C(4294967296):value;
    }
    if(c.dts>INT64_MAX || (c.composition_offset>0 && c.dts>(uint64_t)(INT64_MAX-c.composition_offset)))return MP4_SAMPLE_INVALID;
    Mp4SampleTime time={.dts=c.dts,.pts=(int64_t)c.dts+c.composition_offset,.duration=c.delta};
    ++c.index;--c.timing_left;c.dts+=c.delta;if(s->composition.stride)--c.composition_left;
    *cursor=c;*out=time;return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_sample_time(const Mp4Samples *s,uint32_t index,Mp4SampleTime *out)
{
    if(!s || !out || !s->reader.read_at)return MP4_SAMPLE_INVALID;
    if(index>=s->sample_count)return MP4_SAMPLE_END;
    uint32_t base=0;uint64_t dts=0;uint8_t data[8];Mp4SampleTime time={0};bool found=false;
    for(uint32_t i=0;i<s->timing.count;++i) {
        Mp4SampleResult result=entry(s,s->timing,i,data);if(result!=MP4_SAMPLE_OK)return result;
        uint32_t count=s32(data),delta=s32(data+4);
        if(index-base<count) {time.dts=dts+(uint64_t)(index-base)*delta;time.duration=delta;found=true;break;}
        base+=count;dts+=(uint64_t)count*delta;
    }
    if(!found || time.dts>INT64_MAX)return MP4_SAMPLE_INVALID;
    int64_t offset=0;base=0;found=!s->composition.stride;
    for(uint32_t i=0;i<s->composition.count;++i) {
        Mp4SampleResult result=entry(s,s->composition,i,data);if(result!=MP4_SAMPLE_OK)return result;
        uint32_t count=s32(data);
        if(index-base<count) {
            uint32_t value=s32(data+4);offset=s->composition.version && value>=UINT32_C(0x80000000)?(int64_t)value-INT64_C(4294967296):value;
            found=true;break;
        }
        base+=count;
    }
    if(!found || (offset>0 && time.dts>(uint64_t)(INT64_MAX-offset)))return MP4_SAMPLE_INVALID;
    time.pts=(int64_t)time.dts+offset;*out=time;return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_sample_index_dts(const Mp4Samples *s,uint64_t target,uint32_t *out)
{
    if(!s || !out || !s->reader.read_at)return MP4_SAMPLE_INVALID;
    uint64_t time=target;uint32_t index=0;uint8_t data[8];
    for(uint32_t i=0;i<s->timing.count;++i) {
        Mp4SampleResult result=entry(s,s->timing,i,data);if(result!=MP4_SAMPLE_OK)return result;
        uint32_t count=s32(data),delta=s32(data+4);uint64_t duration=(uint64_t)count*delta;
        if(time<duration) {*out=index+(uint32_t)(time/delta);return MP4_SAMPLE_OK;}
        time-=duration;index+=count;
    }
    if(time)return MP4_SAMPLE_END;
    *out=index;return MP4_SAMPLE_OK;
}
Mp4SampleResult mp4_sample_seek_dts(const Mp4Samples *s,uint64_t target,bool sync,Mp4SampleCursor *out,Mp4Sample *preview)
{
    if(!s || !out || !preview || !s->reader.read_at)return MP4_SAMPLE_INVALID;
    uint32_t index;Mp4SampleResult result=mp4_sample_index_dts(s,target,&index);
    if(result!=MP4_SAMPLE_OK)return result;
    if(index>=s->sample_count)return MP4_SAMPLE_END;
    if(sync) {result=mp4_sample_find_sync(s,index,MP4_SYNC_AT_OR_BEFORE,&index);if(result!=MP4_SAMPLE_OK)return result;}
    return mp4_sample_seek_index(s,index,out,preview);
}
