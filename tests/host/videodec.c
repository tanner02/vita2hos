#define _POSIX_C_SOURCE 200809L
#ifndef TEST_THREADED_MUTEX
#define TEST_THREADED_MUTEX
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include "guest_memory_host.c"
#include "codec_memory_host.h"
#include "../../source/modules/SceVideodec.c"
#include "../../source/module.c"
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_avc.c"
void media_probe_record(const char *format,...){(void)format;}
bool media_probe_active(void){return false;}
void log_printf(const char *format,...) { (void)format; }
typedef int (*QueryAbi)(SceVideodecType,const SceAvcdecQueryDecoderInfo *,SceAvcdecDecoderInfo *);
typedef int (*CreateAbi)(SceVideodecType,SceAvcdecCtrl *,const SceAvcdecQueryDecoderInfo *);
typedef int (*DeleteAbi)(SceAvcdecCtrl *);
typedef int (*DecodeAbi)(const SceAvcdecCtrl *,const SceAvcdecAu *,SceAvcdecArrayPicture *);
typedef int (*StopAbi)(const SceAvcdecCtrl *,SceAvcdecArrayPicture *);
_Static_assert(__builtin_types_compatible_p(__typeof__(&sceAvcdecQueryDecoderMemSize),QueryAbi),"query ABI");
_Static_assert(__builtin_types_compatible_p(__typeof__(&sceAvcdecCreateDecoder),CreateAbi),"create ABI");
_Static_assert(__builtin_types_compatible_p(__typeof__(&sceAvcdecDeleteDecoder),DeleteAbi),"delete ABI");
_Static_assert(__builtin_types_compatible_p(__typeof__(&sceAvcdecDecode),DecodeAbi),"decode ABI");
_Static_assert(__builtin_types_compatible_p(__typeof__(&sceAvcdecDecodeStop),StopAbi),"SDK 15.2 stop ABI");
static void all_bytes(const uint8_t *p,size_t n,uint8_t v) { for(size_t i=0;i<n;++i)assert(p[i]==v); }
static bool read_file(void *context,uint64_t p,void *data,size_t n)
{
    return p<=INT64_MAX && !fseeko(context,(off_t)p,SEEK_SET) && fread(data,1,n,context)==n;
}
static size_t parameter_sets(const uint8_t *data,size_t size,uint8_t *out)
{
    size_t p=6,n=0; unsigned count=data[5]&31;
    for(unsigned array=0;array<2;++array) {
        if(array) { assert(p<size); count=data[p++]; }
        for(unsigned i=0;i<count;++i) {
            assert(size-p>=2); unsigned bytes=(unsigned)data[p]<<8|data[p+1]; p+=2; assert(bytes<=size-p);
            memcpy(out+n,"\0\0\0\1",4); n+=4; memcpy(out+n,data+p,bytes); n+=bytes; p+=bytes;
        }
    }
    return n;
}
static unsigned output_frame(SceAvcdecPicture *picture,uint8_t *allocation,uint32_t capacity,unsigned format,FILE *output,uint32_t w,uint32_t h)
{
    assert(picture->frame.horizontalSize==w && picture->frame.verticalSize==h);
    assert(picture->info.pts.upper==UINT32_MAX && picture->info.pts.lower==UINT32_MAX);
    all_bytes(allocation,16,0xa5); all_bytes(allocation+16+capacity,16,0xa5);
    const uint8_t *p=allocation+16; uint32_t pitch=picture->frame.framePitch,height=picture->frame.frameHeight;
    if(format==0 || format==1 || format==2) {
        unsigned bpp=format==0?4:2;
        for(uint32_t y=0;y<h;++y) { if(output)assert(fwrite(p+(size_t)y*pitch*bpp,1,w*bpp,output)==w*bpp); all_bytes(p+((size_t)y*pitch+w)*bpp,(pitch-w)*bpp,0xa5); }
        all_bytes(p+(size_t)h*pitch*bpp,(size_t)(height-h)*pitch*bpp,0xa5);
    } else {
        uint32_t cp=(pitch+1)/2,cw=(w+1)/2,ch=(h+1)/2,storage_ch=(height+1)/2;
        for(uint32_t y=0;y<h;++y) { if(output)assert(fwrite(p+(size_t)y*pitch,1,w,output)==w); all_bytes(p+(size_t)y*pitch+w,pitch-w,0xa5); }
        all_bytes(p+(size_t)h*pitch,(size_t)(height-h)*pitch,0xa5);
        p+=(size_t)pitch*height;
        for(unsigned plane=0;plane<2;++plane)for(uint32_t y=0;y<ch;++y) {
            if(format==0x10) {
                const uint8_t *row=p+(size_t)plane*cp*storage_ch+(size_t)y*cp;
                if(output)assert(fwrite(row,1,cw,output)==cw);
                all_bytes(row+cw,cp-cw,0xa5);
            } else for(uint32_t x=0;x<cw;++x)if(output)assert(fputc(p[(size_t)y*2*cp+x*2+plane],output)!=EOF);
        }
    }
    return 1;
}

#include "video_legacy.h"
static int run_video(int argc,char **argv,bool legacy)
{
    assert(argc==3);
    FILE *file=fopen(argv[1],"rb"); assert(file && !fseeko(file,0,SEEK_END)); off_t length=ftello(file); assert(length>=0);
    Mp4Reader reader={read_file,file,(uint64_t)length}; Mp4Movie movie; assert(mp4_movie_read(&reader,&movie)==MP4_MOVIE_OK);
    unsigned track=0; while(track<movie.track_count && movie.tracks[track].handler!=MP4_FOURCC('v','i','d','e'))++track; assert(track<movie.track_count);
    Mp4Samples samples; Mp4Box description; Mp4AvcConfig config;
    assert(mp4_samples_open(&reader,&movie.tracks[track],&samples)==MP4_SAMPLE_OK);
    assert(mp4_sample_description(&samples,1,&description)==MP4_SAMPLE_OK && mp4_avc_config(&reader,&description,&config)==MP4_SAMPLE_OK);
    uint8_t *avcc=malloc(config.data_size),*parameters=malloc(config.data_size+2048); assert(avcc && parameters && read_file(file,config.data_offset,avcc,config.data_size));
    size_t prefix=parameter_sets(avcc,config.data_size,parameters); free(avcc);
    SceAvcdecQueryDecoderInfo query={config.width,config.height,4};
    struct { uint32_t before; SceAvcdecDecoderInfo info; uint32_t after; } guarded={0x12345678,{0},0x87654321};
    assert(sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&guarded.info)==0);
    assert(guarded.before==0x12345678 && guarded.after==0x87654321 && guarded.info.frameMemSize>=config.width*config.height*6);
    SceAvcdecDecoderInfo unchanged=guarded.info;
    assert(sceAvcdecQueryDecoderMemSize(0,&query,&guarded.info)==AERR(INVALID_TYPE) && !memcmp(&unchanged,&guarded.info,sizeof(unchanged)));
    assert(module_get_func_export(0x163c3727,0x97e95edb)==(const void *)sceAvcdecQueryDecoderMemSize);
    SceVideodecQueryInitInfoHwAvcdec init={sizeof(init),config.width,config.height,4,1};
    LegacyVideoTest legacy_test={0};uint32_t storage_size=guarded.info.frameMemSize;
    if(legacy)prepare_legacy(&legacy_test,&init,storage_size);
    uint8_t *storage=legacy?legacy_test.frames[0]:malloc(storage_size+32);assert(storage);memset(storage,0xa5,storage_size+32);
    SceAvcdecCtrl control={.handle=0xa5a5,.frameBuf={storage+16,storage_size}},copy=control;
    if(!legacy)assert(sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC,&control,&query)==AERR(NOT_INITIALIZE) && !memcmp(&control,&copy,sizeof(copy)));
    if(!legacy)assert(!sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC,&init));
    assert(sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC,&init)==VERR(ALREADY_USED));
    assert(!sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC,&control,&query) && control.handle!=copy.handle);
    if(legacy)create_legacy_peers(&legacy_test,&query);
    assert(sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC)==VERR(INVALID_STATE));
    const unsigned formats[]={0x10,0,1,2,0x20};
    for(unsigned iteration=0;iteration<5;++iteration) {
        unsigned format=formats[iteration];assert(!sceAvcdecDecodeFlush(&control));
        if(legacy)for(unsigned i=0;i<3;++i)assert(!sceAvcdecDecodeFlush(&legacy_test.extra[i]));
        uint32_t pitch=(config.width+15)&~15u,height=(config.height+15)&~15u,capacity;
        assert(v2h_video_output_size(format,pitch,height,&capacity)==V2H_AVC_OK);
        uint8_t *pixels=malloc(capacity+32); assert(pixels); memset(pixels,0xa5,capacity+32);
        SceAvcdecPicture picture={.size=sizeof(picture),.frame={.pixelType=format,.framePitch=pitch,.frameWidth=pitch,.frameHeight=height,.pPicture={pixels+16,NULL}}};
        picture.frame.opt.rgba.alpha=255;
        if(format==0x10 || format==0x20)memset(&picture.frame.opt,0xa5,sizeof(picture.frame.opt));
        SceAvcdecPicture *list=&picture; SceAvcdecArrayPicture array={.numOfOutput=0x1234,.numOfElm=1,.pPicture=&list};
        char output_path[4096]; int n=snprintf(output_path,sizeof(output_path),"%s-%u.bin",argv[2],format); assert(n>0 && (size_t)n<sizeof(output_path));
        FILE *output=fopen(output_path,"wb"); assert(output);
        Mp4SampleCursor cursor={0}; unsigned count=0;
        for(;;) {
            Mp4Sample sample; Mp4SampleResult result=mp4_sample_next(&samples,&cursor,&sample); if(result==MP4_SAMPLE_END)break; assert(result==MP4_SAMPLE_OK);
            uint8_t *packet=malloc(sample.size); assert(packet && read_file(file,sample.offset,packet,sample.size)); size_t needed;
            assert(mp4_avc_annexb(packet,sample.size,config.nal_length_size,NULL,0,&needed)==MP4_SAMPLE_OK);
            size_t extra=cursor.index==1?prefix:0; uint8_t *annexb=malloc(needed+extra); assert(annexb); memcpy(annexb,parameters,extra);
            assert(mp4_avc_annexb(packet,sample.size,config.nal_length_size,annexb+extra,needed,&needed)==MP4_SAMPLE_OK); free(packet);
            SceAvcdecAu au={.pts={UINT32_MAX,UINT32_MAX},.dts={UINT32_MAX,UINT32_MAX},.es={annexb,(uint32_t)(needed+extra)}};
            if(cursor.index==1) {
                void *saved_output=picture.frame.pPicture[0];
                picture.frame.pPicture[0]=storage+16;
                assert(sceAvcdecDecode(&control,&au,&array)==AERR(INVALID_PARAM) && array.numOfOutput==0x1234);
                picture.frame.pPicture[0]=&picture;
                assert(sceAvcdecDecode(&control,&au,&array)==AERR(INVALID_PARAM) && array.numOfOutput==0x1234);
                picture.frame.pPicture[0]=saved_output;
                picture.frame.pixelType=7; SceAvcdecPicture saved=picture;
                assert(sceAvcdecDecode(&control,&au,&array)==AERR(INVALID_COLOR_FORMAT) && array.numOfOutput==0x1234 && !memcmp(&picture,&saved,sizeof(saved)));
                all_bytes(pixels,capacity+32,0xa5); picture.frame.pixelType=format;
            }
            assert(!sceAvcdecDecode(&control,&au,&array));
            if(legacy)mirror_legacy(&legacy_test,&au,&array,pixels,capacity);
            free(annexb); assert(array.numOfOutput<=1);
            if(array.numOfOutput)count+=output_frame(&picture,pixels,capacity,format,output,config.width,config.height);
            memset(pixels,0xa5,capacity+32);
        }
        for(unsigned i=0;;++i) {
            assert(i<32 && !sceAvcdecDecodeStop(&control,&array));
            if(legacy)mirror_legacy(&legacy_test,NULL,&array,pixels,capacity);
            if(!array.numOfOutput)break;
            count+=output_frame(&picture,pixels,capacity,format,output,config.width,config.height); memset(pixels,0xa5,capacity+32);
        }
        assert(count==samples.sample_count); all_bytes(storage,16,0xa5); all_bytes(storage+16+storage_size,16,0xa5);
        assert(sceAvcdecDecodeAvailableSize(&control)==0);
        if(legacy) {
            for(unsigned i=0;i<3;++i)assert(sceAvcdecDecodeAvailableSize(&legacy_test.extra[i])==0);
            assert(!sceAvcdecDecodeFlush(&legacy_test.extra[0]));
            assert(sceAvcdecDecodeAvailableSize(&legacy_test.extra[0])>0);
            assert(sceAvcdecDecodeAvailableSize(&control)==0 && sceAvcdecDecodeAvailableSize(&legacy_test.extra[1])==0 && sceAvcdecDecodeAvailableSize(&legacy_test.extra[2])==0);
        }
        fclose(output);free(pixels);
    }
    SceAvcdecCtrl stale=control;
    assert(!sceAvcdecDeleteDecoder(&control) && !control.handle && sceAvcdecDeleteDecoder(&stale)==AERR(INVALID_STATE));
    if(legacy) {
        assert(sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC)==VERR(INVALID_STATE));
        for(unsigned i=0;i<3;++i)assert(!sceAvcdecDeleteDecoder(&legacy_test.extra[i]));
    }
    assert(!sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC));
    assert(!sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC,&init));
    assert(!sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC,&control,&query) && control.handle!=stale.handle);
    assert(sceAvcdecDeleteDecoder(&stale)==AERR(INVALID_STATE));
    SceVideodec_finish(); assert(sceAvcdecDeleteDecoder(&control)==AERR(NOT_INITIALIZE)); SceVideodec_finish();
    if(legacy)finish_legacy(&legacy_test);else free(storage);
    free(parameters);fclose(file); puts("Typed Vita video decode: PASS"); return 0;
}

int main(int argc,char **argv)
{
    assert(argc==3);assert(!run_video(argc,argv,false));
    size_t length=strlen(argv[2]);char *name=malloc(length+8);assert(name);
    memcpy(name,argv[2],length);memcpy(name+length,"-legacy",8);
    char *arguments[]={argv[0],argv[1],name};assert(!run_video(3,arguments,true));free(name);return 0;
}
