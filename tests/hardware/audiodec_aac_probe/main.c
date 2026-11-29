/* Owned audio -> typed Vita ABI -> real AAC PCM, including external pools. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <psp2/audiodec.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include "modules/SceCodecEngine.h"
#include "owned_aac.h"
#define REPORT "app0:/audiodec-aac-probe-v1.txt"
#define CANARY UINT32_C(0x6d219ac7)
#define AAC SCE_AUDIODEC_TYPE_AAC
static unsigned passes,failures;
static struct {uint32_t before[64];int16_t data[2048];uint32_t after[64];} pcm,mirror;
#ifndef VITA2HOS_PROBE_HOST
void *memcpy(void *p,const void *q,size_t n){unsigned char *d=p;const unsigned char *s=q;for(size_t i=0;i<n;++i)d[i]=s[i];return p;}
void *memset(void *p,int v,size_t n){unsigned char *d=p;for(size_t i=0;i<n;++i)d[i]=(unsigned char)v;return p;}
#endif
static int equal(const void *a,const void *b,unsigned n)
{const unsigned char *x=a,*y=b;for(unsigned i=0;i<n;++i)if(x[i]!=y[i])return 0;return 1;}
static int filled(const void *p,unsigned n,unsigned char v)
{const unsigned char *s=p;for(unsigned i=0;i<n;++i)if(s[i]!=v)return 0;return 1;}
static void report(const char *tag,int ok,uint32_t detail)
{
    char text[112];unsigned n=0;const char *status=ok?"PASS ":"FAIL ";
    while(*status)text[n++]=*status++;
    while(*tag && n<90)text[n++]=*tag++;
    text[n++]=' ';text[n++]='0';text[n++]='x';
    for(unsigned i=0;i<8;++i)text[n++]="0123456789abcdef"[(detail>>(28-4*i))&15];
    text[n++]='\n';
    int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_APPEND,0),io=fd<0?-1:0;
    for(unsigned at=0;!io && at<n;) {int r=sceIoWrite(fd,text+at,n-at);if(r<=0 || (unsigned)r>n-at)io=-1;else at+=(unsigned)r;}
    if(fd>=0 && sceIoClose(fd)<0)io=-1;
    if(ok && !io)++passes;else ++failures;
}
static int guards(void)
{
    for(unsigned i=0;i<64;++i)if(pcm.before[i]!=CANARY || pcm.after[i]!=CANARY || mirror.before[i]!=CANARY || mirror.after[i]!=CANARY)return 0;
    return 1;
}
static int frame_ok(const OwnedAacCase *c,unsigned index,unsigned *maximum)
{
    if(index>=c->frames || !guards())return 0;
    unsigned samples=1024*c->channels;const int16_t *reference=c->reference+index*samples;
    for(unsigned i=0;i<samples;++i) {
        int delta=(int)pcm.data[i]-(int)reference[i];unsigned magnitude=(unsigned)(delta<0?-delta:delta);
        if(magnitude>*maximum)*maximum=magnitude;
        if(magnitude>2)return 0;
    }
    return filled((unsigned char *)pcm.data+samples*2,sizeof(pcm.data)-samples*2,0xa5);
}
#define REQUIRE(tag,ok,detail) do{int good=(ok);report(tag,good,(uint32_t)(detail));if(!good)goto cleanup;}while(0)
static void run_case(unsigned index)
{
    const OwnedAacCase *c=&owned_aac_cases[index];unsigned maximum=0;
    SceUID backing=-1,pool=-1;unsigned char *raw=NULL,*workspace=NULL;
    int normal_live=0,peer_live=0,aac_ready=0,at9_ready=0,rc,size=0;
    SceAudiodecInfo info={.aac={20,c->adts,c->channels,c->rate,0}},peer_info=info;
    SceAudiodecCtrl normal={.size=sizeof(normal),.wordLength=16,.pInfo=&info},peer=normal;peer.pInfo=&peer_info;
    SceAudiodecCtrl before=normal;SceAudiodecInfo saved_info=info;
    size=sceAudiodecGetContextSize(&normal,AAC);
    REQUIRE("query",size>0 && size<=65536 && !(size&255) && equal(&normal,&before,sizeof(normal)) && equal(&info,&saved_info,sizeof(info)),index);
    backing=sceKernelAllocMemBlock("owned AAC",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,2U<<20,NULL);
    REQUIRE("backing_alloc",backing>0,index);
    void *base=NULL;rc=sceKernelGetMemBlockBase(backing,&base);
    REQUIRE("backing_base",!rc && base && !((uintptr_t)base&((2U<<20)-1)),index);
    pool=sceCodecEngineOpenUnmapMemBlock(base,2U<<20);REQUIRE("pool_open",pool>0,index);
    raw=sceCodecEngineAllocMemoryFromUnmapMemBlock(pool,(uint32_t)size+512,256);
    REQUIRE("workspace_alloc",raw && !((uintptr_t)raw&255),index);
    memset(raw,0xa5,(unsigned)size+512);workspace=raw+256;
    rc=sceAudiodecCreateDecoderExternal(&peer,AAC,(SceUIntVAddr)(uintptr_t)workspace,(uint32_t)size);if(!rc)peer_live=1;
    REQUIRE("external_create",!rc && peer.handle>0 && peer.maxEsSize==(c->adts?1792u:1536u) && peer.maxPcmSize==1024*c->channels*2,index);
    SceAudiodecInitParam at9={.at9={sizeof(at9),2}},aac={.aac={sizeof(aac),1}};
    rc=sceAudiodecInitLibrary(SCE_AUDIODEC_TYPE_AT9,&at9);if(!rc)at9_ready=1;REQUIRE("at9_init",!rc,index);
    rc=sceAudiodecInitLibrary(AAC,&aac);if(!rc)aac_ready=1;REQUIRE("aac_init",!rc,index);
    rc=sceAudiodecCreateDecoder(&normal,AAC);if(!rc)normal_live=1;
    REQUIRE("create",!rc && normal.handle>0 && normal.handle!=peer.handle,index);
    REQUIRE("term_busy",sceAudiodecTermLibrary(AAC)==(int)SCE_AUDIODEC_ERROR_A_HANDLE_IN_USE,index);
    rc=sceKernelFreeMemBlock(backing);REQUIRE("backing_retire",!rc,index);
    base=(void *)(uintptr_t)0x1234;rc=sceKernelGetMemBlockBase(backing,&base);backing=-1;
    REQUIRE("backing_hidden",rc<0 && base==(void *)(uintptr_t)0x1234,index);
    REQUIRE("workspace_busy",sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,raw)==(int)0x80600009,index);
    REQUIRE("pool_busy",sceCodecEngineCloseUnmapMemBlock(pool)==(int)0x80600009,index);
    for(unsigned i=0;i<c->frames;++i) {
        const OwnedAacPacket *packet=&c->packets[i];uint32_t detail=(index<<16)|i;
        memset(pcm.data,0xa5,sizeof(pcm.data));memset(mirror.data,0xa5,sizeof(mirror.data));
        normal.pEs=peer.pEs=(void *)packet->data;normal.maxEsSize=peer.maxEsSize=packet->size;
        normal.pPcm=pcm.data;peer.pPcm=mirror.data;
        rc=sceAudiodecDecode(&normal);
        REQUIRE("decode",!rc && normal.inputEsSize==packet->size && normal.outputPcmSize==1024*c->channels*2,detail);
        REQUIRE("frame",frame_ok(c,i,&maximum),detail);
        rc=sceAudiodecDecodeNFrames(&peer,1);
        REQUIRE("peer",!rc && peer.inputEsSize==packet->size && peer.outputPcmSize==normal.outputPcmSize &&
            equal(pcm.data,mirror.data,sizeof(pcm.data)) && guards(),detail);
    }
cleanup:
    if(normal_live) {rc=sceAudiodecDeleteDecoder(&normal);report("delete",!rc && !normal.handle,index);if(!rc)normal_live=0;}
    if(aac_ready) {rc=sceAudiodecTermLibrary(AAC);report("aac_term",!rc,index);if(!rc)aac_ready=0;}
    if(at9_ready) {rc=sceAudiodecTermLibrary(SCE_AUDIODEC_TYPE_AT9);report("at9_term",!rc,index);if(!rc)at9_ready=0;}
    if(peer_live && !failures) {
        const OwnedAacPacket *packet=&c->packets[0];
        rc=sceAudiodecClearContext(&peer);memset(pcm.data,0xa5,sizeof(pcm.data));
        peer.pEs=(void *)packet->data;peer.maxEsSize=packet->size;peer.pPcm=pcm.data;
        int decoded=rc?rc:sceAudiodecDecode(&peer);
        report("external_after_term",!rc && !decoded && peer.inputEsSize==packet->size &&
            peer.outputPcmSize==1024*c->channels*2 && frame_ok(c,0,&maximum),index);
        int32_t internal=123;rc=sceAudiodecGetInternalError(&peer,&internal);
        report("internal_error",!rc && !internal,index);
    }
    report("pcm_error",maximum<=2,(index<<16)|maximum);
    if(peer_live) {SceUIntVAddr returned=0;rc=sceAudiodecDeleteDecoderExternal(&peer,&returned);
        report("external_delete",!rc && !peer.handle && returned==(SceUIntVAddr)(uintptr_t)workspace,index);}
    if(raw) {
        report("workspace_guards",filled(raw,256,0xa5) && filled(workspace+size,256,0xa5),index);
        report("workspace_free",!sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,raw),index);
    }
    if(pool>0)report("pool_close",!sceCodecEngineCloseUnmapMemBlock(pool),index);
    if(backing>0)report("backing_cleanup",!sceKernelFreeMemBlock(backing),index);
    report("case_done",!failures,index);
}
int module_start(unsigned argc,const void *argv)
{
    (void)argc;(void)argv;
    int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);if(fd<0)return -1;
    const char header[]="audiodec-aac-probe-v1\n";
    int written=sceIoWrite(fd,header,sizeof(header)-1),closed=sceIoClose(fd);
    if(written!=(int)(sizeof(header)-1) || closed)return -1;
    for(unsigned i=0;i<64;++i)pcm.before[i]=pcm.after[i]=mirror.before[i]=mirror.after[i]=CANARY;
    for(unsigned i=0;i<OWNED_AAC_CASES && !failures;++i)run_case(i);
    report("batch_complete",!failures,passes);sceKernelExitProcess(failures?1:0);return failures?-1:0;
}
