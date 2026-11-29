#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "aac_decoder.h"

static uint32_t word(FILE *f)
{uint32_t n;assert(fread(&n,4,1,f)==1);return n;}
static void unchanged(const void *p,size_t n,unsigned char value)
{const unsigned char *s=p;for(size_t i=0;i<n;++i)assert(s[i]==value);}
int main(int argc,char **argv)
{
    assert(argc==3);FILE *input=fopen(argv[1],"rb"),*output=fopen(argv[2],"wb");assert(input && output);
    assert(word(input)==UINT32_C(0x31434141));
    V2hAacConfig config={0};config.sample_rate=word(input);config.channels=word(input);config.is_adts=word(input);
    uint32_t frames=word(input);assert(frames && frames<100 && config.channels>=1 && config.channels<=2);
    assert(!v2h_aac_validate(&config) && v2h_aac_validate(NULL)==V2H_AAC_INVALID);
    V2hAac *d=NULL,*peer=NULL,*sentinel=(void *)1;
    V2hAacConfig invalid=config;invalid.channels=3;
    assert(v2h_aac_create(&invalid,&sentinel)==V2H_AAC_INVALID && sentinel==(void *)1);
    invalid=config;invalid.is_sbr=1;
    assert(v2h_aac_create(&invalid,&sentinel)==V2H_AAC_UNSUPPORTED && sentinel==(void *)1);
    assert(!v2h_aac_create(&config,&d) && !v2h_aac_create(&config,&peer) && d!=peer);
    long page=sysconf(_SC_PAGESIZE);assert(page>=4096);
    unsigned char *mapped=mmap(NULL,(size_t)page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(mapped!=MAP_FAILED);
    assert(!mprotect(mapped+page,(size_t)page,PROT_NONE));
    struct {unsigned char before[32];int16_t samples[4096];unsigned char after[32];} pcm,mirror;
    unsigned char first[1792];uint32_t first_size=0;int16_t initial[2048];
    for(uint32_t i=0;i<frames;++i) {
        uint32_t bytes=word(input);assert(bytes && bytes<=1792);
        unsigned char *data=mapped+page-bytes;assert(fread(data,1,bytes,input)==bytes);
        if(!i){memcpy(first,data,bytes);first_size=bytes;}
        memset(&pcm,0xa5,sizeof(pcm));memset(&mirror,0xa5,sizeof(mirror));
        V2hAacFrame frame={0},other={0};int32_t error=123,other_error=123;
        uint32_t result=v2h_aac_decode(d,data,bytes,pcm.samples,4096,&frame,&error);
        if(result)fprintf(stderr,"AAC decode failed at frame%u status%u internal%08x\n",i,result,(unsigned)error);
        assert(!result && !error && frame.consumed==bytes && frame.samples==1024 && frame.channels==config.channels && frame.sample_rate==config.sample_rate);
        assert(!v2h_aac_decode(peer,data,bytes,mirror.samples,4096,&other,&other_error) && !other_error);
        assert(!memcmp(&frame,&other,sizeof(frame)) && !memcmp(pcm.samples,mirror.samples,4096*sizeof(int16_t)));
        unchanged(pcm.before,sizeof(pcm.before),0xa5);unchanged(pcm.after,sizeof(pcm.after),0xa5);
        unchanged((unsigned char *)pcm.samples+frame.samples*frame.channels*2,sizeof(pcm.samples)-frame.samples*frame.channels*2,0xa5);
        assert(fwrite(pcm.samples,frame.channels*2,frame.samples,output)==frame.samples);
        if(!i)memcpy(initial,pcm.samples,frame.samples*frame.channels*2);
    }
    assert(fgetc(input)==EOF);
    assert(!v2h_aac_reset(d));memset(&pcm,0xa5,sizeof(pcm));V2hAacFrame frame={0};int32_t error=123;
    assert(!v2h_aac_decode(d,first,first_size,pcm.samples,4096,&frame,&error) && !error);
    assert(!memcmp(initial,pcm.samples,frame.samples*frame.channels*2));
    /* Independent peer reset returns its own stream to the same first frame. */
    assert(!v2h_aac_reset(peer));assert(!v2h_aac_decode(peer,first,first_size,mirror.samples,4096,&frame,&error));
    assert(!memcmp(initial,mirror.samples,frame.samples*frame.channels*2));
    /* The Vita interface supplies a maximum input span, not necessarily an
     * access-unit length. Admitted trailing data must not be counted as part
     * of the first unit merely because it fits in that span. */
    uint32_t padded=config.is_adts?1792:1536;assert(first_size<padded);
    unsigned char *with_tail=mapped+page-padded;memset(with_tail,0xa5,padded);memcpy(with_tail,first,first_size);
    assert(!v2h_aac_reset(d));
    assert(!v2h_aac_decode(d,with_tail,padded,pcm.samples,4096,&frame,&error) && !error && frame.consumed==first_size);
    assert(!memcmp(initial,pcm.samples,frame.samples*frame.channels*2));
    V2hAacFrame untouched={11,22,33,44},saved=untouched;
    memset(&pcm,0xa5,sizeof(pcm));error=123;
    assert(v2h_aac_decode(d,first,first_size,pcm.samples,1,&untouched,&error)==V2H_AAC_LIMIT && error==123);
    assert(!memcmp(&untouched,&saved,sizeof(saved)));unchanged(&pcm,sizeof(pcm),0xa5);
    assert(!v2h_aac_reset(d));unsigned char invalid_data[32];memset(invalid_data,0xff,sizeof(invalid_data));
    assert(v2h_aac_decode(d,invalid_data,sizeof(invalid_data),pcm.samples,4096,&untouched,&error)!=V2H_AAC_OK);
    assert(error<0 && !memcmp(&untouched,&saved,sizeof(saved)));unchanged(&pcm,sizeof(pcm),0xa5);
    v2h_aac_destroy(d);v2h_aac_destroy(peer);v2h_aac_destroy(NULL);
    assert(!munmap(mapped,(size_t)page*2) && !fclose(input) && !fclose(output));
    puts("AAC backend: guarded raw/ADTS input, exact consumption, independent contexts, reset and failure preservation passed");
    return 0;
}
