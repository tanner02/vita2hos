#define _GNU_SOURCE
#ifndef TEST_THREADED_MUTEX
#define TEST_THREADED_MUTEX
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <unistd.h>
#include "guest_memory_host.c"
#include "codec_memory_low.h"
#include "../../source/modules/SceAudiodec.c"
#include "../../source/module.c"
bool media_probe_active(void){return false;}
void media_probe_record(const char *format,...){(void)format;}
void log_printf(const char *format,...){(void)format;}
static uint32_t word(FILE *f)
{uint32_t n;assert(fread(&n,4,1,f)==1);return n;}
static void filled(const void *p,size_t n,unsigned char v)
{const unsigned char *s=p;for(size_t i=0;i<n;++i)assert(s[i]==v);}
static SceAudiodecCtrl aac_control(SceAudiodecInfo *info,const V2hAacConfig *config)
{
    memset(info,0xa5,sizeof(*info));
    info->aac=(SceAudiodecInfoAac){20,config->is_adts,config->channels,config->sample_rate,0};
    return (SceAudiodecCtrl){.size=sizeof(SceAudiodecCtrl),.wordLength=16,.pInfo=info};
}
static void query_validation(const V2hAacConfig *config)
{
    SceAudiodecInfo info;SceAudiodecCtrl c=aac_control(&info,config),saved=c;
    SceAudiodecInfo original=info;int bytes=sceAudiodecGetContextSize(&c,SCE_AUDIODEC_TYPE_AAC);
    assert(bytes>0 && !(bytes&255) && !memcmp(&c,&saved,sizeof(c)) && !memcmp(&info,&original,sizeof(info)));
    info.aac.ch=0;assert(sceAudiodecGetContextSize(&c,SCE_AUDIODEC_TYPE_AAC)==(int)SCE_AUDIODEC_AAC_ERROR_INVALID_CH);
    info=original;info.aac.isSbr=1;assert(sceAudiodecGetContextSize(&c,SCE_AUDIODEC_TYPE_AAC)==(int)SCE_AUDIODEC_ERROR_UNSUPPORTED);
    info=original;info.aac.samplingRate=12345;assert(sceAudiodecGetContextSize(&c,SCE_AUDIODEC_TYPE_AAC)<0);
    info=original;info.aac.size=17;assert(sceAudiodecGetContextSize(&c,SCE_AUDIODEC_TYPE_AAC)==(int)SCE_AUDIODEC_ERROR_INVALID_SIZE);
    assert(sceAudiodecGetContextSize((void *)1,SCE_AUDIODEC_TYPE_AAC)==(int)SCE_AUDIODEC_ERROR_INVALID_PTR);
    long page=sysconf(_SC_PAGESIZE);unsigned char *p=mmap(NULL,(size_t)page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(p!=MAP_FAILED && !mprotect(p+page,(size_t)page,PROT_NONE));
    info=original;info.aac.size=16;memcpy(p+page-16,&info,16);c.pInfo=(void *)(p+page-16);
    assert(sceAudiodecGetContextSize(&c,SCE_AUDIODEC_TYPE_AAC)==bytes);
    memcpy(p,&c,sizeof(c));assert(!mprotect(p,(size_t)page,PROT_READ));
    assert(sceAudiodecGetContextSize((void *)p,SCE_AUDIODEC_TYPE_AAC)==bytes && !memcmp(p,&c,sizeof(c)));
    assert(!munmap(p,(size_t)page*2));
}
static void external_budget(SceUID pool,uint32_t bytes,const V2hAacConfig *config)
{
    SceAudiodecInfo infos[8];SceAudiodecCtrl controls[8];unsigned char *raw[8];
    for(unsigned i=0;i<8;++i) {
        controls[i]=aac_control(&infos[i],config);
        raw[i]=sceCodecEngineAllocMemoryFromUnmapMemBlock(pool,bytes+512,256);assert(raw[i]);
        memset(raw[i],0xa5,(size_t)bytes+512);SceAudiodecCtrl before=controls[i];SceAudiodecInfo before_info=infos[i];
        int result=sceAudiodecCreateDecoderExternal(&controls[i],SCE_AUDIODEC_TYPE_AAC,(SceUIntVAddr)(uintptr_t)(raw[i]+256),bytes);
        if(i<7)assert(!result);
        else {
            assert(result==(int)SCE_AUDIODEC_ERROR_ALL_HANDLES_IN_USE);
            assert(!memcmp(&controls[i],&before,sizeof(before)) && !memcmp(&infos[i],&before_info,sizeof(before_info)));
            filled(raw[i],(size_t)bytes+512,0xa5);
        }
    }
    for(unsigned i=0;i<8;++i) {
        if(i<7) {SceUIntVAddr returned=0;assert(!sceAudiodecDeleteDecoderExternal(&controls[i],&returned) && returned==(SceUIntVAddr)(uintptr_t)(raw[i]+256));}
        filled(raw[i],256,0xa5);filled(raw[i]+256+bytes,256,0xa5);
        assert(!sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,raw[i]));
    }
}
int main(int argc,char **argv)
{
    assert(argc==3);FILE *input=fopen(argv[1],"rb"),*out=fopen(argv[2],"wb");assert(input && out);
    assert(word(input)==UINT32_C(0x31434141));
    V2hAacConfig config={0};config.sample_rate=word(input);config.channels=word(input);config.is_adts=word(input);
    uint32_t frames=word(input);assert(frames && frames<100);query_validation(&config);
    assert(!SceSysmem_init(NULL) && !SceCodecEngine_init());
    SceAudiodecInfo info,peer_info;SceAudiodecCtrl c=aac_control(&info,&config),peer=aac_control(&peer_info,&config);
    SceAudiodecCtrl saved=c;SceAudiodecInfo saved_info=info;
    assert(sceAudiodecCreateDecoder(&c,SCE_AUDIODEC_TYPE_AAC)==(int)SCE_AUDIODEC_ERROR_NOT_INITIALIZED);
    assert(!memcmp(&c,&saved,sizeof(c)) && !memcmp(&info,&saved_info,sizeof(info)));
    int size=sceAudiodecGetContextSize(&peer,SCE_AUDIODEC_TYPE_AAC);assert(size>0);
    SceUID memory=sceKernelAllocMemBlock("owned AAC",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,2U<<20,NULL);
    void *base=NULL;assert(memory>0 && !sceKernelGetMemBlockBase(memory,&base));
    SceUID pool=sceCodecEngineOpenUnmapMemBlock(base,2U<<20);assert(pool>0);
    unsigned char *raw=sceCodecEngineAllocMemoryFromUnmapMemBlock(pool,(uint32_t)size+512,256);assert(raw);
    unsigned char *workspace=raw+256;memset(raw,0xa5,(size_t)size+512);
    SceUIntVAddr address=(SceUIntVAddr)(uintptr_t)workspace;
    assert(sceAudiodecCreateDecoderExternal(&peer,SCE_AUDIODEC_TYPE_AAC,address+1,(uint32_t)size)<0);
    assert(sceAudiodecCreateDecoderExternal(&peer,SCE_AUDIODEC_TYPE_AAC,address,(uint32_t)size-1)<0);
    assert(!sceAudiodecCreateDecoderExternal(&peer,SCE_AUDIODEC_TYPE_AAC,address,(uint32_t)size));
    assert(peer.handle>0 && peer.maxEsSize==(config.is_adts?1792:1536) && peer.maxPcmSize==1024*config.channels*2);
    SceAudiodecInitParam init={.aac={sizeof(init),2}},at9_init={.at9={sizeof(at9_init),2}};
    assert(!sceAudiodecInitLibrary(SCE_AUDIODEC_TYPE_AT9,&at9_init));
    assert(!sceAudiodecInitLibrary(SCE_AUDIODEC_TYPE_AAC,&init));
    assert(!sceAudiodecCreateDecoder(&c,SCE_AUDIODEC_TYPE_AAC) && c.handle!=peer.handle);
    SceAudiodecInfo extra_info,overflow_info;SceAudiodecCtrl extra=aac_control(&extra_info,&config),overflow=aac_control(&overflow_info,&config);
    assert(!sceAudiodecCreateDecoder(&extra,SCE_AUDIODEC_TYPE_AAC));
    SceAudiodecCtrl overflow_before=overflow;
    assert(sceAudiodecCreateDecoder(&overflow,SCE_AUDIODEC_TYPE_AAC)==(int)SCE_AUDIODEC_ERROR_ALL_HANDLES_IN_USE);
    assert(!memcmp(&overflow,&overflow_before,sizeof(overflow)) && !sceAudiodecDeleteDecoder(&extra));
    assert(!sceAudiodecTermLibrary(SCE_AUDIODEC_TYPE_AT9));
    assert(sceAudiodecTermLibrary(SCE_AUDIODEC_TYPE_AAC)==(int)SCE_AUDIODEC_ERROR_A_HANDLE_IN_USE);
    external_budget(pool,(uint32_t)size,&config);
    assert(!sceKernelFreeMemBlock(memory) && atomic_load(&codec_test_mappings)==1);
    assert(sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,raw)==(int)0x80600009);
    assert(sceCodecEngineCloseUnmapMemBlock(pool)==(int)0x80600009 && SceCodecEngine_finish()==-1);
    struct {unsigned char before[32],data[8192],after[32];} pcm,mirror;
    unsigned char packet[1792],first[1792],first_pcm[4096];uint32_t first_size=0;
    unsigned char history[3][1792];uint32_t history_size[3]={0};
    for(uint32_t i=0;i<frames;++i) {
        uint32_t bytes=word(input);assert(bytes && bytes<=sizeof(packet) && fread(packet,1,bytes,input)==bytes);
        if(!i){memcpy(first,packet,bytes);first_size=bytes;}
        if(i<3){memcpy(history[i],packet,bytes);history_size[i]=bytes;}
        memset(&pcm,0xa5,sizeof(pcm));memset(&mirror,0xa5,sizeof(mirror));
        c.pEs=peer.pEs=packet;c.maxEsSize=peer.maxEsSize=bytes;c.pPcm=pcm.data;peer.pPcm=mirror.data;
        if(!i) {
            long page=sysconf(_SC_PAGESIZE);unsigned char *readonly=mmap(NULL,(size_t)page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
            assert(readonly!=MAP_FAILED && c.maxPcmSize<=(uint32_t)page);memset(readonly,0xa5,(size_t)page);
            assert(!mprotect(readonly,(size_t)page,PROT_READ));c.pPcm=readonly;
            assert(sceAudiodecDecode(&c)==(int)SCE_AUDIODEC_ERROR_INVALID_PTR && !c.inputEsSize && !c.outputPcmSize);
            filled(readonly,(size_t)page,0xa5);assert(!munmap(readonly,(size_t)page));c.pPcm=pcm.data;
        }
        if(i==3) {
            assert(!sceAudiodecClearContext(&c));
            for(unsigned j=0;j<3;++j) {c.pEs=history[j];c.maxEsSize=history_size[j];assert(!sceAudiodecDecode(&c));}
            c.pEs=packet;c.maxEsSize=bytes;memset(&pcm,0xa5,sizeof(pcm));
        }
        assert(!sceAudiodecDecode(&c) && !sceAudiodecDecodeNFrames(&peer,1));
        uint32_t expected=1024*config.channels*2;
        assert(c.inputEsSize==bytes && peer.inputEsSize==bytes && c.outputPcmSize==expected && peer.outputPcmSize==expected);
        assert(!memcmp(pcm.data,mirror.data,sizeof(pcm.data)));
        filled(pcm.before,32,0xa5);filled(pcm.after,32,0xa5);filled(pcm.data+expected,sizeof(pcm.data)-expected,0xa5);
        assert(fwrite(pcm.data,1,expected,out)==expected);if(!i)memcpy(first_pcm,pcm.data,expected);
    }
    assert(fgetc(input)==EOF && !sceAudiodecClearContext(&c));
    c.pEs=first;c.maxEsSize=first_size;assert(!sceAudiodecDecode(&c) && !memcmp(pcm.data,first_pcm,c.outputPcmSize));
    memset(pcm.data,0xa5,sizeof(pcm.data));assert(sceAudiodecDecodeNFrames(&c,2)==(int)SCE_AUDIODEC_ERROR_INVALID_NFRAMES);
    assert(!c.inputEsSize && !c.outputPcmSize);filled(pcm.data,sizeof(pcm.data),0xa5);
    assert(!sceAudiodecClearContext(&c));memset(packet,0xff,32);c.pEs=packet;c.maxEsSize=32;
    assert(sceAudiodecDecode(&c)<0 && !c.inputEsSize && !c.outputPcmSize);filled(pcm.data,sizeof(pcm.data),0xa5);
    int32_t error=0;assert(!sceAudiodecGetInternalError(&c,&error) && error);
    c.pEs=first;c.maxEsSize=first_size;assert(sceAudiodecDecode(&c)==(int)SCE_AUDIODEC_ERROR_API_FAIL);
    assert(!sceAudiodecClearContext(&c) && !sceAudiodecDecode(&c) && !memcmp(pcm.data,first_pcm,c.outputPcmSize));
    assert(!sceAudiodecDeleteDecoder(&c) && !sceAudiodecTermLibrary(SCE_AUDIODEC_TYPE_AAC));
    assert(!sceAudiodecClearContext(&peer));peer.pEs=first;peer.maxEsSize=first_size;
    assert(!sceAudiodecDecode(&peer) && !memcmp(mirror.data,first_pcm,peer.outputPcmSize));
    SceUIntVAddr returned=0;assert(sceAudiodecDeleteDecoder(&peer)<0);
    uint32_t before_alias,after_alias;memcpy(&before_alias,workspace+size-4,4);
    assert(sceAudiodecDeleteDecoderExternal(&peer,(void *)(workspace+size-4))==(int)SCE_AUDIODEC_ERROR_INVALID_PTR);
    memcpy(&after_alias,workspace+size-4,4);assert(before_alias==after_alias && peer.handle);
    assert(!sceAudiodecDeleteDecoderExternal(&peer,&returned) && returned==address);
    filled(raw,256,0xa5);filled(workspace+size,256,0xa5);
    assert(!sceCodecEngineFreeMemoryFromUnmapMemBlock(pool,raw) && !sceCodecEngineCloseUnmapMemBlock(pool));
    assert(!atomic_load(&codec_test_mappings) && !low_mapping.raw && !span(workspace,1));
    SceAudiodec_finish();assert(!SceCodecEngine_finish() && !SceSysmem_finish());
    assert(!fclose(input) && !fclose(out));
    puts("AAC Vita provider: independent libraries/external context, real PCM, retained pool, bounds, reset and cleanup passed");
}
