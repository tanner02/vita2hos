#include <stdint.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/io/fcntl.h>
#include "byte_equal.h"
#if !defined(__ARM_NEON)
#error Benchmark must exercise NEON
#endif
static int fd=-1,failed;static volatile unsigned sink;
static void row(const char *tag,const uint64_t *v,unsigned count)
{
    char text[240];unsigned n=0;while(*tag)text[n++]=*tag++;
    for(unsigned i=0;i<count;++i) {text[n++]=' ';for(unsigned j=0;j<16;++j)text[n++]="0123456789abcdef"[(v[i]>>(60-j*4))&15];}
    text[n++]='\n';unsigned pos=0;
    while(pos<n) {int r=sceIoWrite(fd,text+pos,n-pos);if(r<=0 || (unsigned)r>n-pos){failed=1;return;}pos+=(unsigned)r;}
}
static __attribute__((noinline)) bool candidate(const void *a,const void *b,size_t n)
{__asm__ volatile("" ::: "memory");return v2h_bytes_equal(a,b,n);}
static __attribute__((noinline)) bool baseline(const void *a,const void *b,size_t n)
{return sceClibMemcmp(a,b,n)==0;}
static uint64_t measure(bool (*fn)(const void *,const void *,size_t),const void *a,const void *b,unsigned n)
{
    uint64_t start=sceKernelGetProcessTimeWide();
    for(unsigned i=0;i<8;++i)sink+=fn(a,b,n);
    return sceKernelGetProcessTimeWide()-start;
}
int module_start(unsigned argc,const void *args)
{
    (void)argc;(void)args;SceUID blocks[3]={-1,-1,-1};unsigned char *memory[3]={0};
    fd=sceIoOpen("app0:/byte-compare-bench-v1.txt",SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);
    if(fd<0)return -1;
    row("byte-compare-bench-v1",NULL,0);
    SceKernelMemBlockType types[3]={SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,SCE_KERNEL_MEMBLOCK_TYPE_USER_RW};
    for(unsigned i=0;i<3;++i) {
        blocks[i]=sceKernelAllocMemBlock("compare-bench",types[i],2*1024*1024,NULL);
        if(blocks[i]<0 || sceKernelGetMemBlockBase(blocks[i],(void **)&memory[i])){failed=1;goto done;}
        for(unsigned j=0;j<2*1024*1024;++j)memory[i][j]=0x35;
    }
    unsigned checks=0;
    for(unsigned mode=0;mode<2;++mode)for(unsigned align=0;align<16;++align)for(unsigned n=0;n<=129;++n) {
        unsigned char *a=memory[mode]+align,*b=memory[2]+(15-align);
        if(!candidate(a,b,n)){failed=1;goto done;}++checks;
        for(unsigned pos=0;pos<n;++pos) {b[pos]^=1;bool equal=candidate(a,b,n);b[pos]^=1;if(equal){failed=1;goto done;}++checks;}
    }
    {uint64_t v[]={checks};row("correctness",v,1);}
    const unsigned sizes[]={4096,65536,1048576};
    for(unsigned mode=0;mode<2;++mode)for(unsigned align=0;align<2;++align)for(unsigned s=0;s<3;++s) {
        const void *a=memory[mode]+align,*b=memory[2]+align;
        for(unsigned round=0;round<7;++round) {
            uint64_t old,newer;
            if(round&1){newer=measure(candidate,a,b,sizes[s]);old=measure(baseline,a,b,sizes[s]);}
            else {old=measure(baseline,a,b,sizes[s]);newer=measure(candidate,a,b,sizes[s]);}
            uint64_t v[]={mode,align,sizes[s],round,8,old,newer};row("timing",v,7);
        }
    }
done:
    for(unsigned i=0;i<3;++i)if(blocks[i]>=0 && sceKernelFreeMemBlock(blocks[i]))failed=1;
    {uint64_t v[]={failed,sink};row("complete",v,2);}
    sceIoClose(fd);sceKernelExitProcess(failed?1:0);return failed?-1:0;
}
