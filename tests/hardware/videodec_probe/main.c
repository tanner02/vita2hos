/* Owned public video ABI batch. Original generated moving media, no game data. */
#include <stdint.h>
#include <stddef.h>
#include <psp2/videodec.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include "owned_fixture.h"
int sceAvcdecDecodeFlush(SceAvcdecCtrl *);
int sceAvcdecDecodeStop(const SceAvcdecCtrl *,SceAvcdecArrayPicture *);
int sceAvcdecDecodeAvailableSize(SceAvcdecCtrl *);
#define REPORT "app0:/videodec-probe-v1.txt"
#define CANARY UINT32_C(0x6d219ac7)
#define CODEC SCE_VIDEODEC_TYPE_HW_AVCDEC
#define GUARDED(type,name) static struct {uint32_t before;type value;uint32_t after;} name
#define ARM(name) do{(name).before=CANARY;(name).after=CANARY;}while(0)
#define GOOD(name) ((name).before==CANARY && (name).after==CANARY)
GUARDED(SceVideodecQueryInitInfoHwAvcdec,init);
GUARDED(SceAvcdecQueryDecoderInfo,query);
GUARDED(SceAvcdecDecoderInfo,memory);
GUARDED(SceAvcdecCtrl,control);
GUARDED(SceAvcdecAu,au);
GUARDED(SceAvcdecPicture,picture);
GUARDED(SceAvcdecArrayPicture,array);
typedef struct {uint32_t lead[64];unsigned char data[65536];uint32_t tail[64];} Storage;
typedef struct {uint32_t lead[64];unsigned char data[16384];uint32_t tail[64];} Pixels;
static Storage storage __attribute__((aligned(256)));
static Pixels pixels __attribute__((aligned(256)));
static SceAvcdecPicture *picture_pointer;
static unsigned failures,passes,reservation;
#ifndef VITA2HOS_PROBE_HOST
void *memcpy(void *dst,const void *src,size_t n) {unsigned char *d=dst;const unsigned char *s=src;for(size_t i=0;i<n;++i)d[i]=s[i];return dst;}
void *memset(void *dst,int value,size_t n) {unsigned char *d=dst;for(size_t i=0;i<n;++i)d[i]=(unsigned char)value;return dst;}
#endif
static void fill(void *p,unsigned n,unsigned char value) {unsigned char *b=p;for(unsigned i=0;i<n;++i)b[i]=value;}
static int same(const void *a,const void *b,unsigned n) {const unsigned char *x=a,*y=b;for(unsigned i=0;i<n;++i)if(x[i]!=y[i])return 0;return 1;}
static int write_all(int fd,const char *p,unsigned n) {while(n){int r=sceIoWrite(fd,p,n);if(r<=0 || (unsigned)r>n)return -1;p+=r;n-=(unsigned)r;}return 0;}
static void report(const char *tag,int ok,uint32_t detail)
{
    char text[128];unsigned n=0;const char *status=ok?"PASS ":"FAIL ";
    while(*status)text[n++]=*status++;
    while(*tag && n<100)text[n++]=*tag++;
    text[n++]=' ';text[n++]='0';text[n++]='x';for(unsigned i=0;i<8;++i)text[n++]="0123456789abcdef"[(detail>>(28-4*i))&15];text[n++]='\n';
    int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_APPEND,0);int io=fd<0?-1:write_all(fd,text,n);if(fd>=0 && sceIoClose(fd)<0)io=-1;
    if(ok && !io)++passes;else ++failures;
}
static int guards(void)
{
    if(!GOOD(init)||!GOOD(query)||!GOOD(memory)||!GOOD(control)||!GOOD(au)||!GOOD(picture)||!GOOD(array))return 0;
    for(unsigned i=0;i<64;++i)if(storage.lead[i]!=CANARY || storage.tail[i]!=CANARY || pixels.lead[i]!=CANARY || pixels.tail[i]!=CANARY)return 0;
    if(reservation)for(unsigned i=reservation;i<sizeof(storage.data);++i)if(storage.data[i]!=0xa5)return 0;
    return 1;
}
static int near(unsigned a,unsigned b) {return a>b?a-b<=1:b-a<=1;}
static unsigned capacity(unsigned format) {return format==0?48*48*4:format<=2?48*48*2:48*48*3/2;}
static void prepare(unsigned format)
{
    fill(&picture.value,sizeof(picture.value),0);fill(pixels.data,sizeof(pixels.data),0xa5);
    picture.value.size=sizeof(picture.value);picture.value.frame.pixelType=format;
    picture.value.frame.framePitch=48;picture.value.frame.frameWidth=48;picture.value.frame.frameHeight=48;
    picture.value.frame.pPicture[0]=pixels.data;picture.value.frame.opt.rgba.alpha=239;
    if(format==0x10 || format==0x20)fill(&picture.value.frame.opt,sizeof(picture.value.frame.opt),0xa5);
    picture_pointer=&picture.value;array.value.numOfOutput=0x1234;array.value.numOfElm=1;array.value.pPicture=&picture_pointer;
}
static int verify_frame(unsigned format,unsigned index)
{
    if(index>=OWNED_FRAMES || array.value.numOfOutput!=1 || !guards())return 0;
    if(picture.value.frame.horizontalSize!=32 || picture.value.frame.verticalSize!=32)return 0;
    uint64_t pts=(uint64_t)picture.value.info.pts.upper<<32|picture.value.info.pts.lower;
    if(pts!=owned_pts[index])return 0;
    const unsigned char *ref=owned_yuv+index*1536,*rgb=owned_rgba+index*4096;
    for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x) {
        const unsigned char *p=pixels.data+(y*48+x)*(format==0?4:2),*r=rgb+(y*32+x)*4;
        if(format==0) {for(unsigned c=0;c<3;++c)if(!near(p[c],r[c]))return 0;if(p[3]!=239)return 0;}
        else if(format==1) {unsigned v=p[0]|(unsigned)p[1]<<8;if(!near(v&31,r[0]>>3)||!near((v>>5)&63,r[1]>>2)||!near(v>>11,r[2]>>3))return 0;}
        else if(format==2) {unsigned v=p[0]|(unsigned)p[1]<<8;if(!(v&0x8000)||!near(v&31,r[0]>>3)||!near((v>>5)&31,r[1]>>3)||!near((v>>10)&31,r[2]>>3))return 0;}
        else if(pixels.data[y*48+x]!=ref[y*32+x])return 0;
    }
    if(format==0x10 || format==0x20)for(unsigned y=0;y<16;++y)for(unsigned x=0;x<16;++x) {
        unsigned u=format==0x10?2304+y*24+x:2304+y*48+x*2;
        unsigned v=format==0x10?2880+y*24+x:u+1;
        if(pixels.data[u]!=ref[1024+y*16+x] || pixels.data[v]!=ref[1280+y*16+x])return 0;
    }
    unsigned cap=capacity(format);
    for(unsigned i=0;i<sizeof(pixels.data);++i) {
        int active=0;
        if(format<=2) {unsigned bpp=format==0?4:2;active=i/(48*bpp)<32 && i%(48*bpp)<32*bpp;}
        else if(i<2304)active=i/48<32 && i%48<32;
        else if(i<cap) {unsigned p=i-2304;if(format==0x10) {p%=576;active=p/24<16 && p%24<16;}else active=p/48<16 && p%48<32;}
        if(!active && pixels.data[i]!=0xa5)return 0;
    }
    return 1;
}
#define REQUIRE(tag,ok,detail) do{int accepted=(ok);report(tag,accepted,(uint32_t)(detail));if(!accepted)goto cleanup;}while(0)
int module_start(unsigned argc,const void *args)
{
    (void)argc;(void)args;int active=0,live=0,rc;SceAvcdecCtrl stale;
    int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);
    if(fd<0)return -1;
    const char header[]="videodec-probe-v1\n";int io=write_all(fd,header,sizeof(header)-1);if(sceIoClose(fd)<0)io=-1;if(io)return -1;
    ARM(init);ARM(query);ARM(memory);ARM(control);ARM(au);ARM(picture);ARM(array);
    for(unsigned i=0;i<64;++i)storage.lead[i]=storage.tail[i]=pixels.lead[i]=pixels.tail[i]=CANARY;
    fill(storage.data,sizeof(storage.data),0xa5);
    query.value=(SceAvcdecQueryDecoderInfo){32,32,4};memory.value.frameMemSize=0;
    rc=sceAvcdecQueryDecoderMemSize(CODEC,&query.value,&memory.value);
    REQUIRE("query",rc==0 && GOOD(memory) && memory.value.frameMemSize>=1536*4 && memory.value.frameMemSize<=sizeof(storage.data),rc);
    reservation=memory.value.frameMemSize;
    init.value=(SceVideodecQueryInitInfoHwAvcdec){sizeof(init.value),32,32,4,1};
    rc=sceVideodecInitLibrary(CODEC,&init.value);if(!rc)active=1;REQUIRE("init",rc==0 && GOOD(init),rc);
    control.value=(SceAvcdecCtrl){.handle=0,.frameBuf={storage.data,reservation}};
    rc=sceAvcdecCreateDecoder(CODEC,&control.value,&query.value);if(!rc)live=1;
    REQUIRE("create",rc==0 && control.value.handle && guards(),rc);
    rc=sceVideodecTermLibrary(CODEC);REQUIRE("term_busy",rc==(int)SCE_VIDEODEC_ERROR_INVALID_STATE,rc);
    rc=sceAvcdecDecodeAvailableSize(&control.value);REQUIRE("available",rc>0,rc);
    const unsigned formats[]={0x10,0,1,2,0x20};
    for(unsigned format_index=0;format_index<5;++format_index) {
        unsigned format=formats[format_index],frames=0;rc=sceAvcdecDecodeFlush(&control.value);REQUIRE("flush",rc==0,format);
        for(unsigned i=0;i<OWNED_FRAMES;++i) {
            prepare(format);const struct OwnedPacket *p=&owned_packets[i];
            au.value=(SceAvcdecAu){.pts={(uint32_t)(p->pts>>32),(uint32_t)p->pts},.dts={(uint32_t)(p->dts>>32),(uint32_t)p->dts},.es={(void *)p->data,p->size}};
            if(!i) {
                picture.value.frame.pixelType=7;SceAvcdecPicture before=picture.value;
                rc=sceAvcdecDecode(&control.value,&au.value,&array.value);
                REQUIRE("reject_format",rc==(int)SCE_AVCDEC_ERROR_INVALID_COLOR_FORMAT && array.value.numOfOutput==0x1234 && same(&before,&picture.value,sizeof(before)),format);
                prepare(format);
            }
            rc=sceAvcdecDecode(&control.value,&au.value,&array.value);
            if(rc || array.value.numOfOutput>1) {report("decode",0,(uint32_t)rc);goto cleanup;}
            if(array.value.numOfOutput) {REQUIRE("frame",verify_frame(format,frames),(format<<16)|frames);++frames;}
        }
        report("inputs",1,format);
        for(unsigned drain=0;;++drain) {
            if(drain>OWNED_FRAMES+1) {report("drain_bound",0,drain);goto cleanup;}
            prepare(format);rc=sceAvcdecDecodeStop(&control.value,&array.value);
            if(rc || array.value.numOfOutput>1) {report("stop",0,(uint32_t)rc);goto cleanup;}
            if(!array.value.numOfOutput)break;
            REQUIRE("frame",verify_frame(format,frames),(format<<16)|frames);++frames;
        }
        REQUIRE("drain",frames==OWNED_FRAMES && guards(),format);
    }
    stale=control.value;rc=sceAvcdecDeleteDecoder(&control.value);if(!rc)live=0;REQUIRE("delete",rc==0 && !control.value.handle,rc);
    rc=sceAvcdecDecodeFlush(&stale);REQUIRE("stale",rc==(int)SCE_AVCDEC_ERROR_INVALID_STATE,rc);
    rc=sceVideodecTermLibrary(CODEC);if(!rc)active=0;REQUIRE("term",rc==0,rc);
cleanup:
    if(live)sceAvcdecDeleteDecoder(&control.value);
    if(active)sceVideodecTermLibrary(CODEC);
    report("guards",guards(),0);report("batch_complete",failures==0,passes);
    sceKernelExitProcess(failures?1:0);return failures?-1:0;
}
