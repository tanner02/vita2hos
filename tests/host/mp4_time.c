#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../source/mp4_box.c"
#include "../../source/mp4_time.c"
#include "mp4_time_vectors.h"
static uint8_t bytes[600000];static size_t used,edts_at,elst_at,entry_at;static unsigned reads,fail;
static Mp4Track track;
static void store_time32(size_t p,uint32_t n){bytes[p]=n>>24;bytes[p+1]=n>>16;bytes[p+2]=n>>8;bytes[p+3]=n;}
static void store_time64(size_t p,uint64_t n){store_time32(p,(uint32_t)(n>>32));store_time32(p+4,(uint32_t)n);}
static size_t begin(uint32_t type){size_t p=used;used+=8;store_time32(p+4,type);return p;}
static void end(size_t p){store_time32(p,(uint32_t)(used-p));}
static bool fixture_read(void *ctx,uint64_t p,void *out,size_t n)
{
 (void)ctx;assert(p<=used && n<=used-p);if(++reads==fail)return false;memcpy(out,bytes+(size_t)p,n);return true;
}
static void scope(void)
{
 Mp4Reader r={fixture_read,NULL,used};Mp4BoxCursor cursor=mp4_box_root(&r);Mp4Box box;
 assert(mp4_box_next(&r,&cursor,&box)==MP4_BOX_OK);track=(Mp4Track){.timescale=48000,.movie_duration=20000,.container=box};reads=fail=0;
}
static void make(unsigned version,unsigned entries,unsigned mode)
{
 memset(bytes,0,sizeof(bytes));used=reads=fail=0;size_t root=begin(MP4_FOURCC('t','r','a','k'));
 if(mode!=1){
  edts_at=begin(MP4_FOURCC('e','d','t','s'));
  if(mode!=2){
   elst_at=begin(MP4_FOURCC('e','l','s','t'));bytes[used]=version;store_time32(used+4,entries);used+=8;entry_at=used;
   for(unsigned i=0;i<entries;++i){
    uint64_t duration=i==0?500:i==2?250:i==3?0:1000;int64_t media=i==0?-1:i==2?96000:1024;
    if(version==1){store_time64(used,duration);store_time64(used+8,(uint64_t)media);store_time32(used+16,i==2?0:0x10000);used+=20;}
    else{store_time32(used,(uint32_t)duration);store_time32(used+4,(uint32_t)media);store_time32(used+8,i==2?0:0x10000);used+=12;}
   }
   end(elst_at);
   if(mode==3){size_t n=used-elst_at;memcpy(bytes+used,bytes+elst_at,n);used+=n;}
  }
  end(edts_at);
  if(mode==4){size_t n=used-edts_at;memcpy(bytes+used,bytes+edts_at,n);used+=n;}
 }
 end(root);scope();
}
static Mp4TimeResult parse(Mp4Timeline *out){Mp4Reader r={fixture_read,NULL,used};return mp4_timeline_open(&r,&track,1000,out);}
static void rejected(Mp4TimeResult expected)
{
 Mp4Timeline a,b;memset(&a,0xa5,sizeof(a));b=a;assert(parse(&a)==expected && !memcmp(&a,&b,sizeof(a)));
}
static void point_rejected(const Mp4Timeline *t,uint64_t at,Mp4TimeResult result)
{
 Mp4TimelinePoint a,b;memset(&a,0xa5,sizeof(a));b=a;assert(mp4_timeline_media_at(t,at,&a)==result && !memcmp(&a,&b,sizeof(a)));
}
static void vectors(void)
{
 for(unsigned i=0;i<sizeof(unsigned_vectors)/sizeof(*unsigned_vectors);++i){
  const __typeof__(*unsigned_vectors) *v=&unsigned_vectors[i];uint64_t result=123;
  assert(mp4_time_rescale_u64(v->value,v->from,v->to,(Mp4TimeRounding)v->ceil,&result)==v->valid);
  assert(result==(v->valid?v->expected:123));
 }
 for(unsigned i=0;i<sizeof(signed_vectors)/sizeof(*signed_vectors);++i){
  const __typeof__(*signed_vectors) *v=&signed_vectors[i];int64_t result=123;
  assert(mp4_time_rescale(v->value,v->from,v->to,(Mp4TimeRounding)v->ceil,&result)==v->valid);
  assert(result==(v->valid?v->expected:123));
 }
 for(unsigned i=0;i<sizeof(timestamp_vectors)/sizeof(*timestamp_vectors);++i){
  const __typeof__(*timestamp_vectors) *v=&timestamp_vectors[i];int64_t result=123;
  Mp4Timeline t={.movie_scale=v->movie_scale,.media_scale=v->media_scale,.edited=true,.count=2,.duration=v->origin,
   .edits={{.movie_start=0,.duration=v->origin,.media_start=-1},{.movie_start=v->origin,.duration=0,.media_start=v->media}}};
  assert(mp4_timeline_timestamp(&t,1,v->pts,(Mp4TimeRounding)v->ceil,&result)==(v->valid?MP4_TIME_OK:MP4_TIME_RANGE));
  assert(result==(v->valid?v->expected:123));
 }
 Mp4Timeline cancellation={.movie_scale=2,.media_scale=1,.edited=true,.count=2,.duration=UINT64_MAX,
  .edits={{.duration=UINT64_MAX-10,.media_start=-1},{.movie_start=UINT64_MAX-10,.duration=10,.media_start=INT64_MAX}}};
 int64_t cancelled=123;
 assert(mp4_timeline_timestamp(&cancellation,1,-1,MP4_TIME_FLOOR,&cancelled)==MP4_TIME_OK && cancelled==-11);
 int64_t s=123;uint64_t u=123;
 assert(!mp4_time_rescale(1,0,1,MP4_TIME_FLOOR,&s) && s==123);
 assert(!mp4_time_rescale_u64(1,1,0,MP4_TIME_CEIL,&u) && u==123);
 assert(!mp4_time_rescale(1,1,1,(Mp4TimeRounding)2,&s) && s==123);
 assert(!mp4_time_rescale_u64(1,1,1,(Mp4TimeRounding)2,&u) && u==123);
 assert(!mp4_time_rescale(1,1,1,MP4_TIME_FLOOR,NULL));
 assert(!mp4_time_rescale_u64(1,1,1,MP4_TIME_FLOOR,NULL));
}
int main(void)
{
 vectors();
 for(unsigned version=0;version<2;++version){
  make(version,5,0);Mp4Timeline t;assert(parse(&t)==MP4_TIME_OK && t.edited && t.count==5 && t.duration==2750 && !t.duration_unknown);
  unsigned total=reads;for(unsigned i=1;i<=total;++i){reads=0;fail=i;rejected(MP4_TIME_IO_ERROR);}fail=0;
  point_rejected(&t,499,MP4_TIME_EMPTY);point_rejected(&t,2750,MP4_TIME_END);
  Mp4TimelinePoint p;assert(mp4_timeline_media_at(&t,500,&p)==MP4_TIME_OK && p.edit==1 && p.media_time==1024 && p.remaining_movie==1000);
  assert(mp4_timeline_media_at(&t,1499,&p)==MP4_TIME_OK && p.media_time==48976 && !p.dwell && p.remaining_movie==1);
  assert(mp4_timeline_media_at(&t,1500,&p)==MP4_TIME_OK && p.media_time==96000 && p.dwell && p.remaining_movie==250);
  assert(mp4_timeline_media_at(&t,1749,&p)==MP4_TIME_OK && p.media_time==96000 && p.remaining_movie==1);
  assert(mp4_timeline_media_at(&t,1750,&p)==MP4_TIME_OK && p.edit==4 && p.media_time==1024);
  int64_t pts=123;
  assert(mp4_timeline_timestamp(&t,1,0,MP4_TIME_FLOOR,&pts)==MP4_TIME_OK && pts==478);
  assert(mp4_timeline_timestamp(&t,1,0,MP4_TIME_CEIL,&pts)==MP4_TIME_OK && pts==479);
  assert(mp4_timeline_timestamp(&t,1,-48000,MP4_TIME_FLOOR,&pts)==MP4_TIME_OK && pts==-522);
  assert(mp4_timeline_timestamp(&t,1,-48000,MP4_TIME_CEIL,&pts)==MP4_TIME_OK && pts==-521);
  assert(mp4_timeline_timestamp(&t,4,1024,MP4_TIME_FLOOR,&pts)==MP4_TIME_OK && pts==1750);
  pts=123;assert(mp4_timeline_timestamp(&t,0,0,MP4_TIME_FLOOR,&pts)==MP4_TIME_EMPTY && pts==123);
  assert(mp4_timeline_timestamp(&t,2,96000,MP4_TIME_FLOOR,&pts)==MP4_TIME_UNSUPPORTED && pts==123);
  assert(mp4_timeline_timestamp(&t,5,0,MP4_TIME_FLOOR,&pts)==MP4_TIME_INVALID && pts==123);
 }
 make(0,0,0);Mp4Timeline t;assert(parse(&t)==MP4_TIME_OK && t.edited && !t.count && !t.duration);point_rejected(&t,0,MP4_TIME_END);
 make(0,0,1);assert(parse(&t)==MP4_TIME_OK && !t.edited);Mp4TimelinePoint p;
 assert(mp4_timeline_media_at(&t,1000,&p)==MP4_TIME_OK && p.media_time==48000 && p.edit==0);point_rejected(&t,20000,MP4_TIME_END);
 track.movie_duration_unknown=true;assert(parse(&t)==MP4_TIME_OK && t.duration_unknown);point_rejected(&t,UINT64_MAX,MP4_TIME_RANGE);
 int64_t pts;assert(mp4_timeline_timestamp(&t,0,-48000,MP4_TIME_FLOOR,&pts)==MP4_TIME_OK && pts==-1000);
 make(0,1,2);rejected(MP4_TIME_INVALID);make(0,1,3);rejected(MP4_TIME_INVALID);make(0,1,4);rejected(MP4_TIME_INVALID);
 make(0,1,0);bytes[elst_at+8]=2;rejected(MP4_TIME_UNSUPPORTED);
 make(0,1,0);bytes[elst_at+11]=1;rejected(MP4_TIME_UNSUPPORTED);
 make(0,1,0);store_time32(elst_at+12,65);rejected(MP4_TIME_LIMIT);
 make(0,1,0);store_time32(elst_at+12,0);rejected(MP4_TIME_INVALID);
 make(0,1,0);store_time32(entry_at+4,0xfffffffe);rejected(MP4_TIME_INVALID);
 make(0,1,0);store_time32(entry_at+8,0x8000);rejected(MP4_TIME_UNSUPPORTED);
 make(0,1,0);store_time32(entry_at+8,0xffffffff);rejected(MP4_TIME_UNSUPPORTED);
 make(1,2,0);store_time64(entry_at,UINT64_MAX);rejected(MP4_TIME_INVALID);
 make(1,1,0);store_time64(entry_at,UINT64_MAX);assert(parse(&t)==MP4_TIME_OK && t.duration==UINT64_MAX);point_rejected(&t,UINT64_MAX,MP4_TIME_END);
 make(1,1,0);store_time64(entry_at+8,UINT64_C(1)<<63);rejected(MP4_TIME_INVALID);
 make(0,1,0);size_t full=used;
 for(size_t n=0;n<full;++n){used=n;track.container.payload_size=n>=8?n-8:0;rejected(MP4_TIME_INVALID);}used=full;
 make(0,1,0);track.container.payload_offset=UINT64_MAX;rejected(MP4_TIME_INVALID);
 make(0,0,1);for(unsigned i=0;i<65536;++i){size_t at=begin(MP4_FOURCC('f','r','e','e'));end(at);}end(0);scope();rejected(MP4_TIME_LIMIT);
 puts("MP4 timing: 3200 independent integer vectors, v0/v1 edits, gaps/dwell/preroll, range and I/O failure preservation: PASS");return 0;
}
