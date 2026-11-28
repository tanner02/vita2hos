/* Shared video API timing workload; original media only, self-exiting. */
#include <stdint.h>
#include <stddef.h>
#include <psp2/videodec.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include "bench_fixture.h"
int sceAvcdecDecodeFlush(SceAvcdecCtrl *);
int sceAvcdecDecodeStop(const SceAvcdecCtrl *,SceAvcdecArrayPicture *);
#define REPORT "app0:/videodec-bench-v1.txt"
#define PIXELS (BENCH_WIDTH*BENCH_HEIGHT)
#define CANARY 0x7ac1526du
static struct {uint32_t head[64];unsigned char data[PIXELS*6];uint32_t tail[64];} pool __attribute__((aligned(256)));
static struct {uint32_t head[64];unsigned char data[PIXELS*4];uint32_t tail[64];} output __attribute__((aligned(256)));
static SceAvcdecCtrl control;
static int fd=-1,failed;
#ifndef VITA2HOS_PROBE_HOST
void *memset(void *p,int v,size_t n) {unsigned char *s=p;for(size_t i=0;i<n;++i)s[i]=(unsigned char)v;return p;}
void *memcpy(void *p,const void *q,size_t n) {unsigned char *d=p;const unsigned char *s=q;for(size_t i=0;i<n;++i)d[i]=s[i];return p;}
#endif
static int record(const char *tag,const uint64_t *values,unsigned count)
{
    char text[256];unsigned n=0;while(*tag && n<48)text[n++]=*tag++;
    for(unsigned i=0;i<count;++i) {text[n++]=' ';for(unsigned j=0;j<16;++j)text[n++]="0123456789abcdef"[(values[i]>>(60-j*4))&15];}
    text[n++]='\n';unsigned pos=0;
    while(pos<n) {int r=sceIoWrite(fd,text+pos,n-pos);if(r<=0 || (unsigned)r>n-pos){failed=1;return -1;}pos+=(unsigned)r;}
    return 0;
}
static int guards(void)
{
    for(unsigned i=0;i<64;++i)if(pool.head[i]!=CANARY || pool.tail[i]!=CANARY || output.head[i]!=CANARY || output.tail[i]!=CANARY)return 0;
    return 1;
}
static unsigned difference(unsigned a,unsigned b) {return a>b?a-b:b-a;}
static int validate(const SceAvcdecPicture *picture,unsigned format,unsigned index)
{
    if(index>=BENCH_FRAMES || !guards() || picture->frame.horizontalSize!=BENCH_WIDTH || picture->frame.verticalSize!=BENCH_HEIGHT)return 0;
    uint64_t pts=(uint64_t)picture->info.pts.upper<<32|picture->info.pts.lower;
    if(pts!=expected_pts[index])return 0;
    if(format==16) {
        uint32_t hash=2166136261u;for(unsigned i=0;i<PIXELS*3/2;++i)hash=(hash^output.data[i])*16777619u;
        if(hash!=expected_hash[index])return 0;
        for(unsigned i=PIXELS*3/2;i<sizeof(output.data);++i)if(output.data[i]!=0xa5)return 0;
    } else {
        for(unsigned i=0;i<sizeof(sample_xy)/sizeof(sample_xy[0]);++i) {
            unsigned offset=(sample_xy[i][1]*BENCH_WIDTH+sample_xy[i][0])*4;
            const unsigned char *reference=expected_rgb+(index*32+i)*3;
            for(unsigned c=0;c<3;++c)if(difference(output.data[offset+c],reference[c])>1)return 0;
            if(output.data[offset+3]!=239)return 0;
        }
    }
    return 1;
}
int module_start(unsigned argc,const void *args)
{
    (void)argc;(void)args;int active=0,live=0,rc=0;unsigned completed=0;
    fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);if(fd<0)return -1;
    if(record("videodec-bench-v1",NULL,0))goto cleanup;
    for(unsigned i=0;i<64;++i)pool.head[i]=pool.tail[i]=output.head[i]=output.tail[i]=CANARY;
    SceAvcdecQueryDecoderInfo query={BENCH_WIDTH,BENCH_HEIGHT,4};SceAvcdecDecoderInfo memory={0};
    SceVideodecQueryInitInfoHwAvcdec init={sizeof(init),BENCH_WIDTH,BENCH_HEIGHT,4,1};
    rc=sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC,&query,&memory);
    if(rc || memory.frameMemSize>sizeof(pool.data) || !memory.frameMemSize)goto cleanup;
    rc=sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC,&init);if(rc)goto cleanup;active=1;
    control.frameBuf.pBuf=pool.data;control.frameBuf.size=memory.frameMemSize;
    rc=sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC,&control,&query);if(rc)goto cleanup;live=1;
    const unsigned formats[]={16,0};
    for(unsigned f=0;f<2;++f)for(unsigned replay=0;replay<2;++replay) {
        unsigned frames=0;uint64_t api=0,maximum=0,validation=0;unsigned format=formats[f];
        rc=sceAvcdecDecodeFlush(&control);if(rc)goto cleanup;
        memset(output.data,0xa5,sizeof(output.data));
        uint64_t begin=sceKernelGetProcessTimeWide();
        for(unsigned call=0;call<BENCH_FRAMES*2+4;++call) {
            SceAvcdecPicture picture={0};picture.size=sizeof(picture);picture.frame.pixelType=format;
            picture.frame.frameWidth=picture.frame.framePitch=BENCH_WIDTH;picture.frame.frameHeight=BENCH_HEIGHT;
            picture.frame.pPicture[0]=output.data;picture.frame.opt.rgba.alpha=239;
            SceAvcdecPicture *pointer=&picture;SceAvcdecArrayPicture array={0,1,&pointer};
            uint64_t start=sceKernelGetProcessTimeWide();
            if(call<BENCH_FRAMES) {
                const struct Packet *p=&packets[call];
                SceAvcdecAu au={.pts={(uint32_t)(p->pts>>32),(uint32_t)p->pts},.dts={(uint32_t)(p->dts>>32),(uint32_t)p->dts},.es={(void *)p->data,p->size}};
                rc=sceAvcdecDecode(&control,&au,&array);
            } else rc=sceAvcdecDecodeStop(&control,&array);
            uint64_t end=sceKernelGetProcessTimeWide(),elapsed=end-start;api+=elapsed;if(elapsed>maximum)maximum=elapsed;
            if(rc || array.numOfOutput>1)goto cleanup;
            if(array.numOfOutput) {
                int good=validate(&picture,format,frames++);validation+=sceKernelGetProcessTimeWide()-end;
                if(!good){rc=-2;goto cleanup;}
            } else if(call>=BENCH_FRAMES)break;
        }
        uint64_t wall=sceKernelGetProcessTimeWide()-begin;
        if(frames!=BENCH_FRAMES || !api || wall<api+validation || !guards()){rc=-3;goto cleanup;}
        uint64_t values[]={format,replay,frames,api,maximum,validation,wall};if(record("METRIC",values,7))goto cleanup;
        ++completed;
    }
cleanup:
    if(live){int result=sceAvcdecDeleteDecoder(&control);if(result)rc=result;}
    if(active){int result=sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC);if(result)rc=result;}
    if(!guards())failed=1;
    uint64_t result[]={completed,(uint32_t)rc,guards()};record(!rc && completed==4 && !failed?"PASS":"FAIL",result,3);
    if(sceIoClose(fd)<0)failed=1;
    int status=rc || completed!=4 || failed; sceKernelExitProcess(status);return status;
}
