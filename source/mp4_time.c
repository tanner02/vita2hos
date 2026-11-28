#include "mp4_time.h"

bool mp4_time_rescale_u64(uint64_t value,uint32_t from,uint32_t to,Mp4TimeRounding rounding,uint64_t *out)
{
    if(!out || !from || !to || (rounding!=MP4_TIME_FLOOR && rounding!=MP4_TIME_CEIL))return false;
    uint64_t quotient=value/from,remainder=value%from;
    if(quotient>UINT64_MAX/to)return false;
    uint64_t whole=quotient*to,partial=remainder*to;
    uint64_t fraction=partial/from;
    if(fraction>UINT64_MAX-whole)return false;
    whole+=fraction;
    if(rounding==MP4_TIME_CEIL && partial%from) {if(whole==UINT64_MAX)return false;++whole;}
    *out=whole;return true;
}
static uint64_t time_magnitude(int64_t value)
{
    return value<0?(uint64_t)(-(value+1))+1:(uint64_t)value;
}
static bool time_signed(uint64_t magnitude,bool negative,int64_t *out)
{
    uint64_t limit=(uint64_t)INT64_MAX+(negative?1u:0u);
    if(magnitude>limit)return false;
    *out=negative?(magnitude==(UINT64_C(1)<<63)?INT64_MIN:-(int64_t)magnitude):(int64_t)magnitude;
    return true;
}
/* Rare cancellation case: a scaled negative offset can exceed UINT64_MAX,
 * yet subtracting the unsigned edit origin yields an ordinary signed PTS.
 * The quotient-times-32-bit-scale needs at most 96 bits. */
static bool time_cancel(uint64_t value,uint32_t from,uint32_t to,Mp4TimeRounding rounding,
                        uint64_t origin,int64_t *out)
{
    uint64_t q=value/from,r=value%from,a=(uint64_t)(uint32_t)q*to,b=(q>>32)*to;
    uint64_t low=a+(b<<32);uint32_t high=(uint32_t)(b>>32)+(low<a);
    uint64_t partial=r*to,addition=partial/from+(rounding==MP4_TIME_CEIL && partial%from);
    uint64_t previous=low;low+=addition;high+=low<previous;
    uint32_t borrow=low<origin;low-=origin;
    if(high<borrow)return false;
    high-=borrow;
    return !high && time_signed(low,true,out);
}
bool mp4_time_rescale(int64_t value,uint32_t from,uint32_t to,Mp4TimeRounding rounding,int64_t *out)
{
    if(!out || (rounding!=MP4_TIME_FLOOR && rounding!=MP4_TIME_CEIL))return false;
    Mp4TimeRounding mode=value<0?(rounding==MP4_TIME_FLOOR?MP4_TIME_CEIL:MP4_TIME_FLOOR):rounding;
    uint64_t magnitude;
    if(!mp4_time_rescale_u64(time_magnitude(value),from,to,mode,&magnitude))return false;
    int64_t result;if(!time_signed(magnitude,value<0,&result))return false;
    *out=result;return true;
}
static uint32_t time32(const uint8_t *p) {return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static uint64_t time64(const uint8_t *p) {return (uint64_t)time32(p)<<32|time32(p+4);}
static int64_t time_i64(uint64_t bits)
{
    return bits<=INT64_MAX?(int64_t)bits:-1-(int64_t)(UINT64_MAX-bits);
}
static Mp4TimeResult time_read(const Mp4Reader *r,const Mp4Box *b,uint64_t position,void *out,size_t size)
{
    if(b->payload_offset>r->size || b->payload_size>r->size-b->payload_offset ||
        position>b->payload_size || size>b->payload_size-position)return MP4_TIME_INVALID;
    return r->read_at(r->context,b->payload_offset+position,out,size)?MP4_TIME_OK:MP4_TIME_IO_ERROR;
}
static Mp4TimeResult time_box(const Mp4Reader *r,Mp4BoxCursor *cursor,Mp4Box *box,unsigned *budget)
{
    if(!*budget)return MP4_TIME_LIMIT;
    --*budget;
    Mp4BoxResult result=mp4_box_next(r,cursor,box);
    switch(result) {
    case MP4_BOX_OK:return MP4_TIME_OK;
    case MP4_BOX_END:return MP4_TIME_END;
    case MP4_BOX_IO_ERROR:return MP4_TIME_IO_ERROR;
    default:return MP4_TIME_INVALID;
    }
}
static Mp4TimeResult edit_list(const Mp4Reader *r,const Mp4Box *b,Mp4Timeline *t)
{
    uint8_t data[20];Mp4TimeResult result=time_read(r,b,0,data,8);if(result!=MP4_TIME_OK)return result;
    if(data[0]>1 || data[1] || data[2] || data[3])return MP4_TIME_UNSUPPORTED;
    bool wide=data[0]!=0;uint32_t count=time32(data+4),stride=wide?20:12;
    if(count>MP4_MAX_EDITS)return MP4_TIME_LIMIT;
    if(b->payload_size!=8+(uint64_t)count*stride)return MP4_TIME_INVALID;
    t->edited=true;t->duration_unknown=false;t->count=count;t->duration=0;
    for(uint32_t i=0;i<count;++i) {
        result=time_read(r,b,8+(uint64_t)i*stride,data,stride);if(result!=MP4_TIME_OK)return result;
        uint64_t duration=wide?time64(data):time32(data);
        uint64_t bits=wide?time64(data+8):time32(data+4);
        int64_t media=wide?time_i64(bits):bits>=UINT32_C(0x80000000)?(int64_t)bits-INT64_C(4294967296):(int64_t)bits;
        uint32_t rate=time32(data+(wide?16:8));
        if(media< -1 || duration>UINT64_MAX-t->duration)return MP4_TIME_INVALID;
        if(rate && rate!=UINT32_C(0x10000))return MP4_TIME_UNSUPPORTED;
        t->edits[i]=(Mp4Edit){t->duration,duration,media,rate==0};t->duration+=duration;
    }
    return MP4_TIME_OK;
}
Mp4TimeResult mp4_timeline_open(const Mp4Reader *r,const Mp4Track *track,uint32_t scale,Mp4Timeline *out)
{
    if(!r || !r->read_at || !track || !out || !scale || !track->timescale ||
        track->container.payload_offset>r->size || track->container.payload_size>r->size-track->container.payload_offset)return MP4_TIME_INVALID;
    Mp4Timeline t={.movie_scale=scale,.media_scale=track->timescale,
        .duration=track->movie_duration,.duration_unknown=track->movie_duration_unknown};
    Mp4BoxCursor cursor=mp4_box_children(&track->container);Mp4Box edts={0};unsigned budget=65536;bool found=false;
    for(;;) {
        Mp4Box b;Mp4TimeResult result=time_box(r,&cursor,&b,&budget);
        if(result==MP4_TIME_END)break;
        if(result!=MP4_TIME_OK)return result;
        if(b.type==MP4_FOURCC('e','d','t','s')) {if(found)return MP4_TIME_INVALID;edts=b;found=true;}
    }
    if(found) {
        cursor=mp4_box_children(&edts);found=false;
        for(;;) {
            Mp4Box b;Mp4TimeResult result=time_box(r,&cursor,&b,&budget);
            if(result==MP4_TIME_END)break;
            if(result!=MP4_TIME_OK)return result;
            if(b.type==MP4_FOURCC('e','l','s','t')) {
                if(found)return MP4_TIME_INVALID;
                found=true;result=edit_list(r,&b,&t);if(result!=MP4_TIME_OK)return result;
            }
        }
        if(!found)return MP4_TIME_INVALID;
    }
    *out=t;return MP4_TIME_OK;
}
Mp4TimeResult mp4_timeline_media_at(const Mp4Timeline *t,uint64_t movie,Mp4TimelinePoint *out)
{
    if(!t || !out || !t->movie_scale || !t->media_scale || t->count>MP4_MAX_EDITS)return MP4_TIME_INVALID;
    if(!t->duration_unknown && movie>=t->duration)return MP4_TIME_END;
    Mp4TimelinePoint point={0};uint64_t base=0,delta=movie;
    point.remaining_movie=t->duration_unknown?UINT64_MAX:t->duration-movie;
    if(t->edited) {
        bool found=false;
        for(uint32_t i=0;i<t->count;++i) {
            const Mp4Edit *e=&t->edits[i];
            if(movie<e->movie_start || movie-e->movie_start>=e->duration)continue;
            if(e->media_start<0)return e->media_start== -1?MP4_TIME_EMPTY:MP4_TIME_INVALID;
            point.edit=i;point.dwell=e->dwell;point.remaining_movie=e->duration-(movie-e->movie_start);
            base=(uint64_t)e->media_start;delta=point.dwell?0:movie-e->movie_start;found=true;break;
        }
        if(!found)return MP4_TIME_END;
    }
    uint64_t ticks;
    if(!mp4_time_rescale_u64(delta,t->movie_scale,t->media_scale,MP4_TIME_FLOOR,&ticks) ||
        base>INT64_MAX || ticks>(uint64_t)INT64_MAX-base)return MP4_TIME_RANGE;
    point.media_time=(int64_t)(base+ticks);*out=point;return MP4_TIME_OK;
}
Mp4TimeResult mp4_timeline_timestamp(const Mp4Timeline *t,uint32_t index,int64_t pts,Mp4TimeRounding rounding,int64_t *out)
{
    if(!t || !out || !t->movie_scale || !t->media_scale || t->count>MP4_MAX_EDITS ||
        (rounding!=MP4_TIME_FLOOR && rounding!=MP4_TIME_CEIL))return MP4_TIME_INVALID;
    uint64_t movie=0;int64_t media=0;
    if(t->edited) {
        if(index>=t->count)return MP4_TIME_INVALID;
        const Mp4Edit *e=&t->edits[index];
        if(e->media_start<0)return e->media_start== -1?MP4_TIME_EMPTY:MP4_TIME_INVALID;
        if(e->dwell)return MP4_TIME_UNSUPPORTED;
        movie=e->movie_start;media=e->media_start;
    } else if(index)return MP4_TIME_INVALID;
    bool negative=pts<media;
    /* Unsigned subtraction represents even INT64_MAX - INT64_MIN exactly. */
    uint64_t delta=negative?(uint64_t)media-(uint64_t)pts:(uint64_t)pts-(uint64_t)media,ticks;
    Mp4TimeRounding mode=negative?(rounding==MP4_TIME_FLOOR?MP4_TIME_CEIL:MP4_TIME_FLOOR):rounding;
    if(!mp4_time_rescale_u64(delta,t->media_scale,t->movie_scale,mode,&ticks)) {
        int64_t cancelled;
        if(!negative || !time_cancel(delta,t->media_scale,t->movie_scale,mode,movie,&cancelled))return MP4_TIME_RANGE;
        *out=cancelled;return MP4_TIME_OK;
    }
    int64_t result;
    if(negative && ticks>movie) {if(!time_signed(ticks-movie,true,&result))return MP4_TIME_RANGE;}
    else {
        uint64_t sum;
        if(negative)sum=movie-ticks;
        else {if(ticks>UINT64_MAX-movie)return MP4_TIME_RANGE;sum=movie+ticks;}
        if(!time_signed(sum,false,&result))return MP4_TIME_RANGE;
    }
    *out=result;return MP4_TIME_OK;
}
