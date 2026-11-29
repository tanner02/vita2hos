#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_avc.c"

static uint8_t fixture[256];
static size_t fixture_size,sps_length,sps_header,pps_count_pos;
static unsigned read_count,fail_read;
static Mp4Box description;
static void store32(size_t p,uint32_t v) { fixture[p]=v>>24; fixture[p+1]=v>>16; fixture[p+2]=v>>8; fixture[p+3]=v; }
static bool fixture_read(void *ctx,uint64_t p,void *out,size_t n)
{
    (void)ctx; if(++read_count==fail_read)return false;
    assert(p<=fixture_size && n<=fixture_size-p && p<=sizeof(fixture) && n<=sizeof(fixture)-p);
    memcpy(out,fixture+(size_t)p,n); return true;
}
static void make(unsigned length,bool high,bool in_band,bool empty)
{
    memset(fixture,0,sizeof(fixture)); read_count=fail_read=0;
    memcpy(fixture+4,in_band?"avc3":"avc1",4);
    fixture[14]=0; fixture[15]=1; fixture[32]=3; fixture[33]=0xc0; fixture[34]=2; fixture[35]=0x20;
    size_t p=86; memcpy(fixture+p+4,"avcC",4); size_t box=p; p+=8;
    fixture[p++]=1; fixture[p++]=high?100:66; fixture[p++]=0; fixture[p++]=30;
    fixture[p++]=0xfc|(length-1); fixture[p++]=0xe0|(empty?0:1);
    if(!empty) { sps_length=p; fixture[p++]=0; fixture[p++]=4; sps_header=p; memcpy(fixture+p,"\x67\x42\0\x1e",4); p+=4; }
    pps_count_pos=p; fixture[p++]=empty?0:1;
    if(!empty) { fixture[p++]=0; fixture[p++]=2; fixture[p++]=0x68; fixture[p++]=0xce; }
    if(high) { fixture[p++]=0xfc; fixture[p++]=0xf8; fixture[p++]=0xf8; fixture[p++]=1; fixture[p++]=0; fixture[p++]=2; fixture[p++]=0x6d; fixture[p++]=0x80; }
    fixture_size=p; store32(box,p-box); store32(0,p);
    description=(Mp4Box){.offset=0,.size=p,.payload_offset=8,.payload_size=p-8,.type=in_band?MP4_FOURCC('a','v','c','3'):MP4_FOURCC('a','v','c','1')};
}
static Mp4SampleResult parse(Mp4AvcConfig *out)
{
    Mp4Reader r={fixture_read,NULL,fixture_size}; return mp4_avc_config(&r,&description,out);
}
static void rejected(Mp4SampleResult result)
{
    Mp4AvcConfig out,before; memset(&out,0xa5,sizeof(out)); memcpy(&before,&out,sizeof(out));
    assert(parse(&out)==result && !memcmp(&out,&before,sizeof(out)));
}
static void framing(void)
{
    for(unsigned length=1;length<=4;length*=2) {
        uint8_t input[16]={0},output[32],before[32]; size_t n=0;
        for(unsigned i=0;i<length;++i)input[n++]=i==length-1?3:0;
        input[n++]=0x65; input[n++]=0xab; input[n++]=0xcd;
        for(unsigned i=0;i<length;++i)input[n++]=i==length-1?2:0;
        input[n++]=0x61; input[n++]=0x12;
        size_t written=99; assert(mp4_avc_annexb(input,n,length,NULL,0,&written)==MP4_SAMPLE_OK && written==13);
        memset(output,0xa5,sizeof(output)); memcpy(before,output,sizeof(output)); written=99;
        assert(mp4_avc_annexb(input,n,length,output,12,&written)==MP4_SAMPLE_LIMIT && written==99 && !memcmp(before,output,sizeof(output)));
        assert(mp4_avc_annexb(input,n,length,output,sizeof(output),&written)==MP4_SAMPLE_OK && written==13);
        assert(!memcmp(output,"\0\0\0\1\x65\xab\xcd\0\0\0\1\x61\x12",13) && output[13]==0xa5);
        for(size_t cut=1;cut<n;++cut) {
            if(cut==length+3)continue; /* a complete first NAL is valid */
            memset(output,0xa5,sizeof(output)); written=99;
            assert(mp4_avc_annexb(input,cut,length,output,sizeof(output),&written)==MP4_SAMPLE_INVALID && written==99 && !memcmp(before,output,sizeof(output)));
        }
        uint8_t saved[16]; memcpy(saved,input,sizeof(input)); written=99;
        assert(mp4_avc_annexb(input,n,length,input,sizeof(input),&written)==MP4_SAMPLE_INVALID && written==99 && !memcmp(saved,input,sizeof(input)));
        assert(mp4_avc_annexb(input,n,length,input+1,sizeof(input)-1,&written)==MP4_SAMPLE_INVALID && !memcmp(saved,input,sizeof(input)));
        input[length]=0xe5;
        assert(mp4_avc_annexb(input,n,length,NULL,0,&written)==MP4_SAMPLE_INVALID);
    }
    size_t n=42; assert(mp4_avc_annexb(NULL,0,4,NULL,0,&n)==MP4_SAMPLE_OK && !n);
    assert(mp4_avc_annexb(NULL,1,4,NULL,0,&n)==MP4_SAMPLE_INVALID);
    assert(mp4_avc_annexb(NULL,0,3,NULL,0,&n)==MP4_SAMPLE_INVALID);
    const uint8_t zero[]={0}; n=42;
    assert(mp4_avc_annexb(zero,1,1,NULL,0,&n)==MP4_SAMPLE_INVALID && n==42);
}
static bool file_read(void *ctx,uint64_t p,void *out,size_t n)
{
    return p<=INT64_MAX && !fseeko(ctx,(off_t)p,SEEK_SET) && fread(out,1,n,ctx)==n;
}
static void write_parameters(FILE *output,const uint8_t *data,size_t size)
{
    size_t p=6; unsigned count=data[5]&31;
    for(unsigned array=0;array<2;++array) {
        if(array) { assert(p<size); count=data[p++]; }
        for(unsigned i=0;i<count;++i) {
            assert(size-p>=2); unsigned n=(unsigned)data[p]<<8|data[p+1]; p+=2; assert(n<=size-p);
            assert(fwrite("\0\0\0\1",1,4,output)==4 && fwrite(data+p,1,n,output)==n); p+=n;
        }
    }
}
static void prefix_tests(void)
{
    const unsigned char config[]={1,66,0,30,255,226,0,2,0x67,0x80,0,2,0x67,0x81,2,0,2,0x68,0x80,0,1,0x68};
    const unsigned char expected[]={0,0,1,0x67,0x80,0,0,0,1,0x67,0x81,0,0,0,1,0x68,0x80,0,0,0,1,0x68};
    unsigned char output[64];size_t needed=0;
    assert(mp4_avc_parameter_prefix(config,sizeof(config),NULL,0,&needed)==MP4_SAMPLE_OK && needed==sizeof(expected));
    memset(output,0xa5,sizeof(output));size_t written=123;
    assert(mp4_avc_parameter_prefix(config,sizeof(config),output,needed-1,&written)==MP4_SAMPLE_LIMIT && written==123);
    for(unsigned i=0;i<sizeof(output);++i)assert(output[i]==0xa5);
    assert(mp4_avc_parameter_prefix(config,sizeof(config),output,sizeof(output),&written)==MP4_SAMPLE_OK);
    assert(written==sizeof(expected) && !memcmp(output,expected,written) && output[written]==0xa5);
    for(size_t n=0;n<sizeof(config);++n) {
        memset(output,0xa5,sizeof(output));written=123;
        assert(mp4_avc_parameter_prefix(config,n,output,sizeof(output),&written)!=MP4_SAMPLE_OK && written==123);
        for(unsigned i=0;i<sizeof(output);++i)assert(output[i]==0xa5);
    }
    unsigned char overlap[64];memcpy(overlap,config,sizeof(config));written=123;
    assert(mp4_avc_parameter_prefix(overlap,sizeof(config),overlap+1,sizeof(overlap)-1,&written)==MP4_SAMPLE_INVALID && written==123);
    assert(!memcmp(overlap,config,sizeof(config)));
}
int main(int argc,char **argv)
{
    prefix_tests();
    framing();
    for(unsigned length=1;length<=4;length*=2)for(unsigned high=0;high<2;++high)for(unsigned band=0;band<2;++band) {
        make(length,high,band,false); Mp4AvcConfig out; assert(parse(&out)==MP4_SAMPLE_OK);
        assert(out.width==960 && out.height==544 && out.nal_length_size==length && out.sps_count==1 && out.pps_count==1);
        assert(out.in_band_parameters==!!band && out.extension_count==high && out.profile==(high?100:66));
        unsigned total=read_count;
        for(unsigned i=1;i<=total;++i) { read_count=0; fail_read=i; rejected(MP4_SAMPLE_IO_ERROR); }
    }
    make(4,false,true,true); Mp4AvcConfig out; assert(parse(&out)==MP4_SAMPLE_OK && !out.sps_count && !out.pps_count);
    make(4,false,false,true); rejected(MP4_SAMPLE_INVALID);
    make(3,false,false,false); rejected(MP4_SAMPLE_INVALID);
    make(4,false,false,false); fixture[sps_length]=0xff; rejected(MP4_SAMPLE_INVALID);
    make(4,false,false,false); fixture[sps_header]=0xe7; rejected(MP4_SAMPLE_INVALID);
    make(4,false,false,false); fixture[sps_header]=0x68; rejected(MP4_SAMPLE_INVALID);
    make(4,false,false,false); fixture[94]=2; rejected(MP4_SAMPLE_UNSUPPORTED);
    make(4,false,false,false); fixture[98]&=3; rejected(MP4_SAMPLE_INVALID);
    make(4,false,false,false); fixture[32]=fixture[33]=0; rejected(MP4_SAMPLE_INVALID);
    make(4,true,false,false); fixture[fixture_size-8]=0; rejected(MP4_SAMPLE_INVALID);
    make(4,false,false,false); size_t child_size=fixture_size-86;
    memcpy(fixture+fixture_size,fixture+86,child_size); fixture_size+=child_size;
    description.size=fixture_size; description.payload_size=fixture_size-8; rejected(MP4_SAMPLE_INVALID);
    make(4,false,false,false); store32(86,(1u<<20)+9);
    fixture_size=86+(1u<<20)+9; description.size=fixture_size; description.payload_size=fixture_size-8;
    rejected(MP4_SAMPLE_LIMIT);
    make(4,false,false,false); fixture_size+=4; description.size+=4; description.payload_size+=4; assert(parse(&out)==MP4_SAMPLE_OK);
    fixture[fixture_size-1]=1; rejected(MP4_SAMPLE_INVALID);
    make(4,false,false,false); size_t full=fixture_size;
    for(size_t n=8;n<full;++n) { fixture_size=n; description.size=n; description.payload_size=n-8; rejected(MP4_SAMPLE_INVALID); }
    if(argc==3) {
        FILE *file=fopen(argv[1],"rb"),*output=fopen(argv[2],"wb"); assert(file && output && !fseeko(file,0,SEEK_END));
        off_t size=ftello(file); assert(size>=0); Mp4Reader r={file_read,file,(uint64_t)size}; Mp4Movie movie;
        assert(mp4_movie_read(&r,&movie)==MP4_MOVIE_OK); bool found=false;
        for(unsigned i=0;i<movie.track_count;++i)if(movie.tracks[i].handler==MP4_FOURCC('v','i','d','e')) {
            assert(!found); found=true; Mp4Samples samples; assert(mp4_samples_open(&r,&movie.tracks[i],&samples)==MP4_SAMPLE_OK);
            Mp4Box desc; assert(mp4_sample_description(&samples,1,&desc)==MP4_SAMPLE_OK && mp4_avc_config(&r,&desc,&out)==MP4_SAMPLE_OK);
            uint8_t *config=malloc(out.data_size); assert(config && file_read(file,out.data_offset,config,out.data_size));
            write_parameters(output,config,out.data_size); free(config);
            Mp4SampleCursor c={0};
            for(;;) {
                Mp4Sample sample; Mp4SampleResult result=mp4_sample_next(&samples,&c,&sample); if(result==MP4_SAMPLE_END)break;
                assert(result==MP4_SAMPLE_OK && sample.description_index==1);
                uint8_t *packet=malloc(sample.size); assert(packet && file_read(file,sample.offset,packet,sample.size)); size_t needed;
                assert(mp4_avc_annexb(packet,sample.size,out.nal_length_size,NULL,0,&needed)==MP4_SAMPLE_OK);
                uint8_t *annexb=malloc(needed); assert(annexb && mp4_avc_annexb(packet,sample.size,out.nal_length_size,annexb,needed,&needed)==MP4_SAMPLE_OK);
                assert(fwrite(annexb,1,needed,output)==needed); free(packet); free(annexb);
            }
            printf("AVC profile=%u level=%u dimensions=%ux%u length=%u samples=%u\n",out.profile,out.level,out.width,out.height,out.nal_length_size,c.index);
        }
        assert(found); fclose(file); assert(!fclose(output));
    }
    puts("MP4 AVC: PASS"); return 0;
}
