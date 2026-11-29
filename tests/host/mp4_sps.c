#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../source/mp4_box.c"
#include "../../source/mp4_avc.c"
typedef struct {unsigned char bytes[2048];unsigned bits;} Writer;
static void put(Writer *w,uint32_t value,unsigned count)
{
    assert(count<=32 && w->bits+count<=sizeof(w->bytes)*8);
    for(unsigned i=count;i;--i) {unsigned p=w->bits++;w->bytes[p/8]|=(unsigned char)(((value>>(i-1))&1)<<(7-p%8));}
}
static void ue(Writer *w,uint32_t value)
{
    assert(value<UINT32_MAX);uint32_t code=value+1;unsigned width=0;
    for(uint32_t copy=code;copy;copy>>=1)++width;
    put(w,0,width-1);put(w,code,width);
}
static size_t make(unsigned char *nal,unsigned profile,unsigned refs,bool vui,bool scaling,bool hrd)
{
    Writer w={0};put(&w,profile,8);put(&w,0,8);put(&w,30,8);ue(&w,0);
    if(profile!=66) {
        ue(&w,1);ue(&w,0);ue(&w,0);put(&w,0,1);put(&w,scaling,1);
        if(scaling)for(unsigned i=0;i<8;++i) {put(&w,i==0,1);if(!i)for(unsigned j=0;j<16;++j)ue(&w,0);}
    }
    ue(&w,0);ue(&w,0);ue(&w,0);ue(&w,refs);put(&w,0,1);ue(&w,3);ue(&w,2);put(&w,1,1);put(&w,1,1);
    put(&w,vui,1);if(vui) {ue(&w,0);ue(&w,1);ue(&w,0);ue(&w,1);}
    put(&w,vui,1);
    if(vui) {
        put(&w,1,1);put(&w,14,8);put(&w,0,1);
        put(&w,1,1);put(&w,5,3);put(&w,1,1);put(&w,1,1);put(&w,0x010101,24);
        put(&w,1,1);ue(&w,0);ue(&w,0);
        put(&w,1,1);put(&w,1001,32);put(&w,60000,32);put(&w,1,1);
        put(&w,hrd,1);
        if(hrd) {ue(&w,0);put(&w,0,8);ue(&w,0);ue(&w,0);put(&w,1,1);put(&w,0,20);}
        put(&w,0,1);if(hrd)put(&w,0,1);put(&w,0,1);put(&w,1,1);put(&w,1,1);
        ue(&w,2);ue(&w,1);ue(&w,16);ue(&w,16);ue(&w,2);ue(&w,4);
    }
    put(&w,1,1);while(w.bits%8)put(&w,0,1);
    size_t out=0;unsigned zeros=0;nal[out++]=0x67;
    for(unsigned i=0;i<w.bits/8;++i) {
        unsigned b=w.bytes[i];if(zeros==2 && b<=3) {nal[out++]=3;zeros=0;}
        nal[out++]=(unsigned char)b;zeros=b==0?zeros+1:0;
    }
    return out;
}
static void rejected(const void *data,size_t size)
{
    Mp4AvcSps before,out;memset(&before,0xa5,sizeof(before));out=before;
    assert(mp4_avc_sps(data,size,&out)!=MP4_SAMPLE_OK && !memcmp(&out,&before,sizeof(out)));
}
static int inspect(const char *path)
{
    FILE *file=fopen(path,"rb");assert(file && !fseeko(file,0,SEEK_END));off_t size=ftello(file);assert(size>0 && size<=1<<20 && !fseeko(file,0,SEEK_SET));
    unsigned char *data=malloc((size_t)size);assert(data && fread(data,1,(size_t)size,file)==(size_t)size && !fclose(file));
    Mp4AvcSps out;Mp4SampleResult result=mp4_avc_sps(data,(size_t)size,&out);free(data);
    if(result!=MP4_SAMPLE_OK) {printf("ERROR %u\n",(unsigned)result);return 1;}
    printf("SPS %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n",out.profile,out.level,out.width,out.height,
        out.max_ref_frames,out.max_dec_frame_buffering,out.num_reorder_frames,out.sar_num,out.sar_den,out.num_units_in_tick,out.time_scale,
        out.aspect_present,out.timing_present,out.bitstream_restriction,out.frame_mbs_only);return 0;
}
int main(int argc,char **argv)
{
    if(argc==2)return inspect(argv[1]);
    assert(argc==1);
    unsigned char nal[4096];Mp4AvcSps out;
    for(unsigned profile=0;profile<3;++profile)for(unsigned scaling=0;scaling<2;++scaling)for(unsigned hrd=0;hrd<2;++hrd) {
        size_t size=make(nal,profile==0?66:profile==1?100:244,3,true,scaling,hrd);
        assert(mp4_avc_sps(nal,size,&out)==MP4_SAMPLE_OK);
        assert(out.profile==(profile==0?66:profile==1?100:244) && out.level==30 && out.width==62 && out.height==46 && out.coded_width==64 && out.coded_height==48);
        assert(out.max_ref_frames==3 && out.max_dec_frame_buffering==4 && out.num_reorder_frames==2);
        assert(out.aspect_present && out.sar_num==4 && out.sar_den==3 && out.timing_present && out.fixed_frame_rate && out.num_units_in_tick==1001 && out.time_scale==60000);
        for(size_t n=0;n<size;++n)rejected(nal,n);
    }
    size_t size=make(nal,66,2,false,false,false);assert(mp4_avc_sps(nal,size,&out)==MP4_SAMPLE_OK);
    assert(out.width==64 && out.height==48 && !out.aspect_present && !out.timing_present && !out.bitstream_restriction && !out.max_dec_frame_buffering);
    nal[0]|=0x80;rejected(nal,size);nal[0]=0x65;rejected(nal,size);
    size=make(nal,66,17,false,false,false);rejected(nal,size);
    const unsigned char escaped[]={0,0,3,1};uint32_t word=123;
    Mp4Bits bits={.data=escaped,.size=sizeof(escaped),.escaped=true};assert(mp4_bits_read(&bits,24,&word) && word==1);
    const unsigned char invalid[]={0,0,3,4};bits=(Mp4Bits){.data=invalid,.size=sizeof(invalid),.escaped=true};word=123;
    assert(!mp4_bits_read(&bits,24,&word) && word==123);
    unsigned char zeros[5]={0};bits=(Mp4Bits){.data=zeros,.size=sizeof(zeros)};word=123;assert(!mp4_bits_ue(&bits,&word) && word==123);
    puts("MP4 SPS metadata, scaling/HRD escapes and failure bounds: PASS");return 0;
}
