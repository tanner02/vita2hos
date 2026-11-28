#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../source/mp4_box.c"
#include "../../source/mp4_audio.c"
static unsigned char bytes[1100000];
static size_t used,es_length,decoder_length,dsi_length,decoder_header,es_header,config_at,esds_at;
static unsigned calls,fail;
static Mp4Box description;
static void put32(size_t at,uint32_t n){for(unsigned i=0;i<4;++i)bytes[at+i]=(uint8_t)(n>>(24-8*i));}
static void byte(unsigned n){assert(used<sizeof(bytes));bytes[used++]=(uint8_t)n;}
static size_t begin_box(uint32_t type){size_t p=used;used+=8;put32(p+4,type);return p;}
static void end_box(size_t at){put32(at,(uint32_t)(used-at));}
static size_t begin_descriptor(unsigned tag,unsigned length){byte(tag);size_t at=used;for(unsigned i=0;i<length;++i)byte(i+1==length?0:128);return at;}
static void end_descriptor(size_t at,unsigned length){size_t n=used-at-length;for(unsigned i=0;i<length;++i){bytes[at+length-1-i]=(uint8_t)((n&127)|(i?128:0));n>>=7;}assert(!n);}
static bool read_at(void *ctx,uint64_t at,void *out,size_t size)
{
 (void)ctx;assert(at<=used && size<=used-at);if(++calls==fail)return false;memcpy(out,bytes+(size_t)at,size);return true;
}
static void make(unsigned length,unsigned flags,int dsi,unsigned extras)
{
 memset(bytes,0,sizeof(bytes));used=0;calls=fail=0;
 size_t entry=begin_box(MP4_FOURCC('m','p','4','a'));used+=28;bytes[14]=0;bytes[15]=1;bytes[25]=2;bytes[27]=16;put32(32,44100u<<16);
 esds_at=begin_box(MP4_FOURCC('e','s','d','s'));used+=4;
 es_length=begin_descriptor(3,length);es_header=used;byte(0);byte(42);byte(flags);
 if(flags&128){byte(0);byte(17);}if(flags&64){byte(3);byte('a');byte('b');byte('c');}if(flags&32){byte(0);byte(18);}
 decoder_length=begin_descriptor(4,length);decoder_header=used;byte(0x40);byte(0x15);byte(1);byte(2);byte(3);
 put32(used,128000);used+=4;put32(used,96000);used+=4;
 if(dsi){dsi_length=begin_descriptor(5,length);config_at=used;byte(0x12);byte(0x10);end_descriptor(dsi_length,length);}
 for(unsigned i=0;i<extras;++i){byte(0x7f);byte(0);}
 end_descriptor(decoder_length,length);byte(6);byte(1);byte(2);end_descriptor(es_length,length);end_box(esds_at);end_box(entry);
 description=(Mp4Box){.offset=0,.size=used,.payload_offset=8,.payload_size=used-8,.type=MP4_FOURCC('m','p','4','a')};
}
static Mp4SampleResult parse(Mp4AudioConfig *out){Mp4Reader r={read_at,NULL,used};return mp4_audio_config(&r,&description,out);}
static void rejected(Mp4SampleResult expected){Mp4AudioConfig a,b;memset(&a,0xa5,sizeof(a));b=a;assert(parse(&a)==expected && !memcmp(&a,&b,sizeof(a)));}
int main(void)
{
 for(unsigned length=1;length<=4;++length)for(unsigned flags=0;flags<8;++flags){
  make(length,flags<<5,1,2);Mp4AudioConfig c;assert(parse(&c)==MP4_SAMPLE_OK);
  assert(c.data_offset==config_at && c.data_size==2 && c.channels==2 && c.sample_size==16 && c.sample_rate_fixed==(44100u<<16));
  assert(c.object_type==0x40 && c.stream_type==5 && !c.upstream && c.es_id==42 && c.decoder_buffer_size==0x10203 && c.max_bitrate==128000 && c.average_bitrate==96000);
  unsigned total=calls;for(unsigned i=1;i<=total;++i){calls=0;fail=i;rejected(MP4_SAMPLE_IO_ERROR);}fail=0;
 }
 make(1,0,0,0);bytes[decoder_header]=0x6b;Mp4AudioConfig c;assert(parse(&c)==MP4_SAMPLE_OK && !c.data_size && !c.data_offset);
 make(1,0,1,0);bytes[decoder_header+1]|=2;assert(parse(&c)==MP4_SAMPLE_OK && c.upstream);
 make(4,0,1,0);bytes[es_length+3]=127;rejected(MP4_SAMPLE_INVALID);
 make(4,0,1,0);bytes[es_length+3]=128;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);bytes[decoder_length]=127;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);bytes[dsi_length]=127;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);bytes[dsi_length]=0;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);bytes[decoder_header+1]&=~1u;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);bytes[decoder_header+1]=0x11;rejected(MP4_SAMPLE_UNSUPPORTED);
 make(1,0,1,0);bytes[esds_at+8]=1;rejected(MP4_SAMPLE_UNSUPPORTED);
 make(1,0,1,0);bytes[16]=1;rejected(MP4_SAMPLE_UNSUPPORTED);
 make(1,64,1,0);bytes[es_header+3]=255;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);bytes[es_length-1]=4;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);bytes[decoder_length-1]=5;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);bytes[dsi_length-1]=3;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);put32(esds_at+4,MP4_FOURCC('w','a','v','e'));rejected(MP4_SAMPLE_UNSUPPORTED);
 make(1,0,1,0);description.type=MP4_FOURCC('e','n','c','a');rejected(MP4_SAMPLE_UNSUPPORTED);
 /* Duplicate nested DSI, decoder and ES descriptors each remain in bounds. */
 for(unsigned which=0;which<3;++which){
  make(1,0,1,0);size_t begin=which==0?dsi_length-1:which==1?decoder_length-1:es_length-1;
  size_t end=which==0?config_at+2:which==1?used-3:used;
  size_t n=end-begin;memmove(bytes+end+n,bytes+end,used-end);memcpy(bytes+end,bytes+begin,n);used+=n;
  if(which<2)bytes[es_length]+=(uint8_t)n;
  if(which==0)bytes[decoder_length]+=(uint8_t)n;
  put32(esds_at,(uint32_t)(used-esds_at));put32(0,(uint32_t)used);description.size=used;description.payload_size=used-8;rejected(MP4_SAMPLE_INVALID);
 }
 make(4,0,1,65536);rejected(MP4_SAMPLE_LIMIT);
 make(4,0,1,524288);rejected(MP4_SAMPLE_LIMIT);
 make(1,0,1,0);used+=4;description.size=used;description.payload_size=used-8;put32(0,(uint32_t)used);
 assert(parse(&c)==MP4_SAMPLE_OK);bytes[used-1]=1;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);size_t tail=begin_box(MP4_FOURCC('f','r','e','e'));end_box(tail);
 description.size=used;description.payload_size=used-8;put32(0,(uint32_t)used);assert(parse(&c)==MP4_SAMPLE_OK);
 make(1,0,1,0);size_t esds_size=used-esds_at;memcpy(bytes+used,bytes+esds_at,esds_size);used+=esds_size;
 description.size=used;description.payload_size=used-8;put32(0,(uint32_t)used);rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);put32(esds_at+4,MP4_FOURCC('f','r','e','e'));rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);size_t full=used;
 for(size_t n=0;n<full;++n){used=n;description.payload_size=n>=8?n-8:0;rejected(MP4_SAMPLE_INVALID);}used=full;
 make(1,0,1,0);description.payload_offset=UINT64_MAX;rejected(MP4_SAMPLE_INVALID);
 make(1,0,1,0);description.payload_size=UINT64_MAX;rejected(MP4_SAMPLE_INVALID);
 puts("MP4 audio descriptor bounds, failure atomicity and extraction: PASS");return 0;
}
