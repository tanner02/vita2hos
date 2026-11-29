/* Owned MP4 callback -> guest unit ABI -> public AVC decode integration. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <psp2/videodec.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include "modules/SceMp4.h"
#include "owned_fixture.h"
#ifdef MP4_LEGACY_MEMORY_PROBE
#include "modules/SceVideodec.h"
#include "modules/SceCodecEngine.h"
#include <psp2/kernel/sysmem.h>
#endif
int sceAvcdecDecodeFlush(SceAvcdecCtrl *);
int sceAvcdecDecodeStop(const SceAvcdecCtrl *,SceAvcdecArrayPicture *);
#ifdef MP4_LEGACY_MEMORY_PROBE
#define REPORT "app0:/mp4-decode-probe-v3.txt"
#elif defined(MP4_TRACE_INFO_PROBE)
#define REPORT "app0:/mp4-decode-probe-v2.txt"
#else
#define REPORT "app0:/mp4-decode-probe-v1.txt"
#endif
#define CANARY UINT32_C(0x6d219ac7)
#define CODEC SCE_VIDEODEC_TYPE_HW_AVCDEC
static struct {uint32_t before[64];unsigned char data[262144];uint32_t after[64];} blocks[8] __attribute__((aligned(256)));
static unsigned sizes[8],allocations,frees,opens,closes,reads,failures,passes;
static struct {uint32_t before[64];unsigned char data[65536];uint32_t after[64];} decoder_memory __attribute__((aligned(256)));
static struct {uint32_t before[64];unsigned char data[4096];uint32_t after[64];} pixels __attribute__((aligned(256)));
static struct {uint32_t before[2],words[13],after[2];} unit;
static unsigned char copied[65536];
static SceAvcdecCtrl decoder;
static SceAvcdecPicture picture;
static SceAvcdecArrayPicture pictures;
static SceAvcdecPicture *picture_pointer;
#ifdef MP4_LEGACY_MEMORY_PROBE
static SceAvcdecCtrl peer;
static SceUID backing=-1,pool=-1;
static unsigned char *workspace_raw,*workspace,*frame_raw[2];
static uint32_t workspace_bytes,frame_bytes;
static int peer_live;
static int filled(const unsigned char *p,unsigned n,unsigned char value)
{for(unsigned i=0;i<n;++i)if(p[i]!=value)return 0;return 1;}
#endif
#ifdef MP4_THREAD_SPIN
/* Owned ABI fixture: keep execution in an audited guest function while the
 * native observer samples it. No extra MP4 report rows or game addresses. */
static __attribute__((noinline,used)) void thread_probe_chunk(void)
{
    __asm__ volatile("movw r0,#0x4240\nmovt r0,#0xf\n1: subs r0,r0,#1\nbne 1b" ::: "r0","cc");
}
static void hold_for_thread_sampling(void)
{
    char text[]="thread-probe-fixture-v1\nspin_pc 0x00000000\n";
    uint32_t pc=(uint32_t)(uintptr_t)thread_probe_chunk;
    const unsigned digits=sizeof("thread-probe-fixture-v1\nspin_pc 0x")-1;
    for(unsigned i=0;i<8;++i)text[digits+i]="0123456789abcdef"[(pc>>(28-i*4))&15];
    int fd=sceIoOpen("app0:/thread-probe-fixture-v1.txt",SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);
    if(fd>=0) {sceIoWrite(fd,text,sizeof(text)-1);sceIoClose(fd);}
    uint64_t start=sceKernelGetProcessTimeWide();
    do {thread_probe_chunk();}while(sceKernelGetProcessTimeWide()-start<UINT64_C(4000000));
}
#endif
#ifndef VITA2HOS_PROBE_HOST
void *memcpy(void *p,const void *q,size_t n){unsigned char *d=p;const unsigned char *s=q;for(size_t i=0;i<n;++i)d[i]=s[i];return p;}
void *memset(void *p,int v,size_t n){unsigned char *d=p;for(size_t i=0;i<n;++i)d[i]=(unsigned char)v;return p;}
#endif
static int equal(const void *a,const void *b,unsigned n)
{
    const unsigned char *x=a,*y=b;for(unsigned i=0;i<n;++i)if(x[i]!=y[i])return 0;return 1;
}
static void report(const char *tag,int ok,uint32_t detail)
{
    char text[128];unsigned n=0;const char *status=ok?"PASS ":"FAIL ";
    while(*status)text[n++]=*status++;
    while(*tag && n<100)text[n++]=*tag++;
    text[n++]=' ';text[n++]='0';text[n++]='x';for(unsigned i=0;i<8;++i)text[n++]="0123456789abcdef"[(detail>>(28-4*i))&15];text[n++]='\n';
    int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_APPEND,0);int io=fd<0?-1:0;
    for(unsigned at=0;!io && at<n;) {int r=sceIoWrite(fd,text+at,n-at);if(r<=0 || (unsigned)r>n-at)io=-1;else at+=(unsigned)r;}
    if(fd>=0 && sceIoClose(fd)<0)io=-1;
    if(ok && !io)++passes;else ++failures;
}
static int guards(void)
{
    for(unsigned i=0;i<2;++i)if(unit.before[i]!=CANARY || unit.after[i]!=CANARY)return 0;
    for(unsigned i=0;i<64;++i) {
        if(decoder_memory.before[i]!=CANARY || decoder_memory.after[i]!=CANARY || pixels.before[i]!=CANARY || pixels.after[i]!=CANARY)return 0;
        for(unsigned j=0;j<8;++j) {
            if(blocks[j].before[i]!=CANARY || blocks[j].after[i]!=CANARY)return 0;
            if(sizes[j] && blocks[j].data[sizes[j]+i]!=0xa5)return 0;
        }
    }
    return 1;
}
static void *allocate_block(void *object,uint32_t alignment,uint32_t size)
{
    (void)object;if(!alignment || (alignment&(alignment-1)) || alignment>256 || !size || size>sizeof(blocks[0].data)-64)return NULL;
    for(unsigned i=0;i<8;++i)if(!sizes[i]) {sizes[i]=size;++allocations;memset(blocks[i].data,0xa5,sizeof(blocks[i].data));return blocks[i].data;}
    return NULL;
}
static void free_block(void *object,void *data)
{
    (void)object;if(!guards())++failures;
    for(unsigned i=0;i<8;++i)if(data==blocks[i].data && sizes[i]) {sizes[i]=0;++frees;return;}
    ++failures;
}
static int open_source(void *object,const char *path){(void)object;(void)path;++opens;return 0;}
static int close_source(void *object){(void)object;++closes;return 0;}
static uint64_t source_size(void *object){(void)object;return sizeof(owned_movie);}
static int source_read(void *object,uint8_t *data,uint64_t offset,uint32_t size)
{
    (void)object;++reads;if(offset>sizeof(owned_movie) || size>sizeof(owned_movie)-offset)return -1;
    unsigned n=size>97?97:size;memcpy(data,owned_movie+(unsigned)offset,n);return (int)n;
}
static void prepare_picture(void)
{
    memset(pixels.data,0xa5,sizeof(pixels.data));memset(&picture,0,sizeof(picture));
    picture.size=sizeof(picture);picture.frame.pixelType=0x10;picture.frame.framePitch=48;
    picture.frame.frameWidth=48;picture.frame.frameHeight=48;picture.frame.pPicture[0]=pixels.data;
    picture_pointer=&picture;pictures=(SceAvcdecArrayPicture){.numOfOutput=0x1234,.numOfElm=1,.pPicture=&picture_pointer};
}
static int frame_ok(unsigned index)
{
    if(index>=OWNED_FRAMES || pictures.numOfOutput!=1 || !guards() || picture.frame.horizontalSize!=32 || picture.frame.verticalSize!=32)return 0;
    uint64_t pts=(uint64_t)picture.info.pts.upper<<32|picture.info.pts.lower;if(pts!=owned_pts[index])return 0;
    const unsigned char *ref=owned_yuv+index*1536;
    for(unsigned y=0;y<32;++y)for(unsigned x=0;x<48;++x)if(pixels.data[y*48+x]!=(x<32?ref[y*32+x]:0xa5))return 0;
    for(unsigned plane=0;plane<2;++plane)for(unsigned y=0;y<24;++y)for(unsigned x=0;x<24;++x) {
        unsigned char expected=y<16 && x<16?ref[1024+plane*256+y*16+x]:0xa5;
        if(pixels.data[2304+plane*576+y*24+x]!=expected)return 0;
    }
    for(unsigned i=1536;i<2304;++i)if(pixels.data[i]!=0xa5)return 0;
    for(unsigned i=3456;i<sizeof(pixels.data);++i)if(pixels.data[i]!=0xa5)return 0;
    return 1;
}
#define REQUIRE(tag,ok,detail) do{int good=(ok);report(tag,good,(uint32_t)(detail));if(!good)goto cleanup;}while(0)
int module_start(unsigned argc,const void *argv)
{
    (void)argc;(void)argv;uint32_t handle=0,count=0;uint64_t duration=0;int active=0,live=0,rc;
    int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);if(fd<0)return -1;
#ifdef MP4_LEGACY_MEMORY_PROBE
    const char header[]="mp4-decode-probe-v3\n";
#elif defined(MP4_TRACE_INFO_PROBE)
    const char header[]="mp4-decode-probe-v2\n";
#else
    const char header[]="mp4-decode-probe-v1\n";
#endif
    int written=sceIoWrite(fd,header,sizeof(header)-1);int closed=sceIoClose(fd);if(written!=(int)(sizeof(header)-1) || closed)return -1;
    for(unsigned i=0;i<64;++i) {
        decoder_memory.before[i]=decoder_memory.after[i]=pixels.before[i]=pixels.after[i]=CANARY;
        for(unsigned j=0;j<8;++j)blocks[j].before[i]=blocks[j].after[i]=CANARY;
    }
    for(unsigned i=0;i<2;++i)unit.before[i]=unit.after[i]=CANARY;
    SceAvPlayerFileReplacement file={NULL,open_source,close_source,source_read,source_size};Mp4Allocator allocator={NULL,allocate_block,free_block};
    handle=sceMp4OpenFile("owned.mp4",&file,&allocator,0,0,0,0);REQUIRE("open",handle && opens==1 && !reads,handle);
    rc=sceMp4StartFileStreaming(handle,&count,&duration);REQUIRE("start",!rc && count==1 && duration==20000,count);
#ifdef MP4_TRACE_INFO_PROBE
    struct {uint32_t before[2],words[80],after[2];} compact;
    struct {uint32_t before[2],words[86],after[2];} named;
    for(unsigned i=0;i<2;++i)compact.before[i]=compact.after[i]=named.before[i]=named.after[i]=CANARY;
    memset(compact.words,0xa5,sizeof(compact.words));memset(named.words,0xa5,sizeof(named.words));
    rc=sceMp4_D5B26179(handle,0,compact.words);
    REQUIRE("metadata_compact",!rc && compact.words[0]==0 && compact.words[1]==1 && compact.words[2]==32 && compact.words[3]==32 &&
        compact.before[0]==CANARY && compact.before[1]==CANARY && compact.after[0]==CANARY && compact.after[1]==CANARY,0);
    rc=sceMp4GetStreamInfo(handle,0,named.words);
    REQUIRE("metadata_named",!rc && named.words[0]==0 && named.words[1]==1 && named.words[2]==32 && named.words[3]==32 &&
        named.before[0]==CANARY && named.before[1]==CANARY && named.after[0]==CANARY && named.after[1]==CANARY,0);
#ifdef MP4_THREAD_SPIN
    hold_for_thread_sampling();
#endif
#endif
    unsigned warm_reads=reads;REQUIRE("enable",!sceMp4EnableStream(handle,0,1),0);
    SceAvcdecQueryDecoderInfo query={32,32,4};SceAvcdecDecoderInfo memory={0};
    rc=sceAvcdecQueryDecoderMemSize(CODEC,&query,&memory);REQUIRE("query",!rc && memory.frameMemSize<=sizeof(decoder_memory.data),rc);
#ifdef MP4_LEGACY_MEMORY_PROBE
    SceVideodecQueryInitInfo config={.hwAvc={sizeof(config.hwAvc),64,64,4,2}};
    struct {uint32_t before,size,after;} amount={CANARY,0,CANARY};
    rc=sceVideodecQueryMemSize(CODEC,&config,&amount.size);
    REQUIRE("library_query",!rc && amount.size && amount.size<=65536 && !(amount.size&255) && amount.before==CANARY && amount.after==CANARY,0);
    workspace_bytes=amount.size;frame_bytes=memory.frameMemSize;
    SceKernelAllocMemBlockOpt options={.size=sizeof(options),.attr=SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT,.alignment=1U<<20};
    backing=sceKernelAllocMemBlock("owned legacy AVC",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,10U<<20,&options);
    REQUIRE("backing_alloc",backing>0,0);
    void *base=NULL;rc=sceKernelGetMemBlockBase(backing,&base);REQUIRE("backing_base",!rc && base && !((uintptr_t)base&((1U<<20)-1)),0);
    pool=sceCodecEngineOpenUnmapMemBlock(base,10U<<20);REQUIRE("pool_open",pool>0,0);
    workspace_raw=sceCodecEngineAllocMemoryFromUnmapMemBlock(pool,workspace_bytes+512,256);
    REQUIRE("workspace_alloc",workspace_raw && !((uintptr_t)workspace_raw&255),0);
    workspace=workspace_raw+256;memset(workspace_raw,0xa5,workspace_bytes+512);
    for(unsigned i=0;i<2;++i) {
        frame_raw[i]=sceCodecEngineAllocMemoryFromUnmapMemBlock(pool,(1U<<20)+frame_bytes+256,1U<<20);
        REQUIRE("frame_alloc",frame_raw[i] && !((uintptr_t)frame_raw[i]&((1U<<20)-1)),i);
        memset(frame_raw[i]+(1U<<20)-256,0xa5,frame_bytes+512);
    }
    SceVideodecMemoryInfo descriptor={{0x11,0x22,0x33},workspace,workspace_bytes},saved=descriptor;
    rc=sceVideodecInitLibraryWithUnmapMem(CODEC,&descriptor,&config);if(!rc)active=1;
    REQUIRE("init",!rc && equal(&descriptor,&saved,sizeof(saved)),rc);
    decoder=(SceAvcdecCtrl){.frameBuf={frame_raw[0]+(1U<<20),frame_bytes}};
#else
    SceVideodecQueryInitInfoHwAvcdec init={sizeof(init),32,32,4,1};rc=sceVideodecInitLibrary(CODEC,&init);if(!rc)active=1;REQUIRE("init",!rc,rc);
    decoder=(SceAvcdecCtrl){.frameBuf={decoder_memory.data,memory.frameMemSize}};
#endif
    rc=sceAvcdecCreateDecoder(CODEC,&decoder,&query);if(!rc)live=1;REQUIRE("create",!rc && decoder.handle,rc);
#ifdef MP4_LEGACY_MEMORY_PROBE
    peer=(SceAvcdecCtrl){.frameBuf={frame_raw[1]+(1U<<20),frame_bytes}};
    rc=sceAvcdecCreateDecoder(CODEC,&peer,&query);if(!rc)peer_live=1;
    REQUIRE("peer_create",!rc && peer.handle && peer.handle!=decoder.handle,0);
    rc=sceKernelFreeMemBlock(backing);REQUIRE("backing_retire",!rc,0);
    base=(void *)(uintptr_t)0x1234;
    rc=sceKernelGetMemBlockBase(backing,&base);backing=-1;
    REQUIRE("backing_hidden",rc<0 && base==(void *)(uintptr_t)0x1234,0);
    REQUIRE("pool_busy",sceCodecEngineCloseUnmapMemBlock(pool)==(int)0x80600009,0);
    REQUIRE("workspace_busy",sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,workspace_raw)==(int)0x80600009,0);
    REQUIRE("frame_busy",sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,frame_raw[0])==(int)0x80600009,0);
#endif
    for(unsigned mode=0;mode<3;++mode) {
        unsigned frames=0;
        if(mode==1)sceMp4_D2871F1C(handle);
        if(mode==2)sceMp4_CB91CEBC(handle);
        rc=mode==2?sceMp4JumpPTS(handle,0):sceMp4Reset(handle);REQUIRE("position",!rc,mode);
        REQUIRE("flush",!sceAvcdecDecodeFlush(&decoder),mode);
#ifdef MP4_LEGACY_MEMORY_PROBE
        REQUIRE("peer_flush",!sceAvcdecDecodeFlush(&peer),mode);
#endif
        unsigned reference_size=0;
        if(mode==2) {
            REQUIRE("reference_next",sceMp4GetNextUnit2Ref(handle,unit.words)==1,0);
            REQUIRE("reference_previous",!sceMp4GetNextUnit3Ref(handle,unit.words),0);
            reference_size=unit.words[2];
            REQUIRE("reference_copy",reference_size<=sizeof(copied) && !sceMp4GetNextUnitData(handle,copied),reference_size);
        }
        for(unsigned i=0;i<OWNED_FRAMES;++i) {
            rc=sceMp4GetNextUnit(handle,unit.words);
            REQUIRE("unit",!rc && unit.words[2] && unit.words[2]<=sizeof(copied)-64 && !unit.words[11] && guards(),(mode<<16)|i);
            if(mode==2 && !i)REQUIRE("reference_preserved",reference_size==unit.words[2] && equal(copied,(void *)(uintptr_t)unit.words[0],reference_size),0);
            REQUIRE("copy",!sceMp4GetNextUnitData(handle,copied) && equal(copied,(void *)(uintptr_t)unit.words[0],unit.words[2]),(mode<<16)|i);
            memset(copied+unit.words[2],0,64);prepare_picture();
            SceAvcdecAu au={.pts={unit.words[5],unit.words[4]},.dts={unit.words[7],unit.words[6]},.es={copied,unit.words[2]}};
            rc=sceAvcdecDecode(&decoder,&au,&pictures);REQUIRE("decode",!rc && pictures.numOfOutput<=1,(mode<<16)|i);
#ifdef MP4_LEGACY_MEMORY_PROBE
            unsigned produced=pictures.numOfOutput,frame_index=frames;
#endif
            if(pictures.numOfOutput) {REQUIRE("frame",frame_ok(frames),(mode<<16)|frames);++frames;}
#ifdef MP4_LEGACY_MEMORY_PROBE
            prepare_picture();rc=sceAvcdecDecode(&peer,&au,&pictures);
            REQUIRE("peer_decode",!rc && pictures.numOfOutput==produced && (!produced || frame_ok(frame_index)),(mode<<16)|i);
#endif
        }
        REQUIRE("eof",sceMp4GetNextUnit(handle,unit.words)==1,mode);
        for(unsigned drain=0;;++drain) {
            REQUIRE("drain_bound",drain<=OWNED_FRAMES+1,mode);prepare_picture();rc=sceAvcdecDecodeStop(&decoder,&pictures);
            REQUIRE("stop",!rc && pictures.numOfOutput<=1,mode);
            unsigned produced=pictures.numOfOutput;
#ifdef MP4_LEGACY_MEMORY_PROBE
            unsigned frame_index=frames;
#endif
            if(produced) {REQUIRE("frame",frame_ok(frames),(mode<<16)|frames);++frames;}
#ifdef MP4_LEGACY_MEMORY_PROBE
            prepare_picture();rc=sceAvcdecDecodeStop(&peer,&pictures);
            REQUIRE("peer_stop",!rc && pictures.numOfOutput==produced && (!produced || frame_ok(frame_index)),mode);
#endif
            if(!produced)break;
        }
        REQUIRE("frames",frames==OWNED_FRAMES,mode);
        REQUIRE("reader",mode==0?reads==warm_reads:reads>warm_reads,mode);
    }
    REQUIRE("reader_stop",!sceMp4_C05DFF01(handle),0);
cleanup:
    if(live)report("delete",!sceAvcdecDeleteDecoder(&decoder),0);
#ifdef MP4_LEGACY_MEMORY_PROBE
    if(peer_live) {
        report("term_busy",sceVideodecTermLibrary(CODEC)<0,0);
        report("peer_delete",!sceAvcdecDeleteDecoder(&peer),0);
    }
#endif
    if(active)report("term",!sceVideodecTermLibrary(CODEC),0);
#ifdef MP4_LEGACY_MEMORY_PROBE
    if(workspace_raw) {
        report("workspace_guards",filled(workspace_raw,256,0xa5) && filled(workspace+workspace_bytes,256,0xa5),0);
        report("workspace_used",!filled(workspace,workspace_bytes,0xa5),0);
        report("workspace_free",!sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,workspace_raw),0);
    }
    for(unsigned i=0;i<2;++i)if(frame_raw[i]) {
        report("frame_guards",filled(frame_raw[i]+(1U<<20)-256,256,0xa5) && filled(frame_raw[i]+(1U<<20)+frame_bytes,256,0xa5),i);
        report("frame_free",!sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,frame_raw[i]),i);
    }
    if(pool>0)report("pool_close",!sceCodecEngineCloseUnmapMemBlock(pool),0);
    if(backing>0)report("backing_cleanup",!sceKernelFreeMemBlock(backing),0);
#endif
    if(handle) {report("close",!sceMp4CloseFile(handle),0);sceMp4ReleaseBuffer(handle,unit.words);}
    report("cleanup",opens==closes && allocations==frees && guards(),allocations);
    report("batch_complete",!failures,passes);sceKernelExitProcess(failures?1:0);return failures?-1:0;
}
