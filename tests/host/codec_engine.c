#define _GNU_SOURCE
#define TEST_THREADED_MUTEX
#define TEST_THREADED_RWLOCK
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "../../source/modules/SceSysmem.c"
#include "../../source/codec_pool.c"
static bool fail_metadata;
static void *engine_calloc(size_t n,size_t size)
{if(fail_metadata){fail_metadata=false;return NULL;}return calloc(n,size);}
#define calloc engine_calloc
#include "../../source/modules/SceCodecEngine.c"
#undef calloc
#include "../../source/module.c"

static atomic_uint mappings;
void log_printf(const char *format,...){(void)format;}
bool media_probe_active(void){return false;}
void media_probe_record(const char *format,...){(void)format;}
DkMemBlock dk_map_memblock(DkDevice device,void *address,uint32_t size,uint32_t flags)
{
    (void)device;(void)address;(void)size;(void)flags;
    void *p=malloc(1);if(p)atomic_fetch_add(&mappings,1);return p;
}
void dkMemBlockDestroy(DkMemBlock p)
{assert(p && atomic_fetch_sub(&mappings,1));free(p);}
static SceUID backing(void **base)
{
    SceUID uid=sceKernelAllocMemBlock("codec test",SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,3U<<20,NULL);
    assert(uid>0 && !sceKernelGetMemBlockBase(uid,base));return uid;
}
static pthread_barrier_t ready,proceed;
typedef struct {SceUID uid;unsigned tag;} Worker;
static void *worker(void *opaque)
{
    Worker *w=opaque;SceCodecEngineLease lease={0};
    unsigned char *p=sceCodecEngineAllocMemoryFromUnmapMemBlock(w->uid,1024,256);assert(p);
    assert(SceCodecEngine_pin_span(p,1024,&lease)==CODEC_SPAN_PINNED);
    pthread_barrier_wait(&ready);pthread_barrier_wait(&proceed);
    for(unsigned round=0;round<100;++round) {
        memset(p,(int)w->tag,1024);sched_yield();
        for(unsigned i=0;i<1024;++i)assert(p[i]==w->tag);
        assert(SceCodecEngine_unpin_span(&lease));
        assert(!sceCodecEngineFreeMemoryFromUnmapMemBlock(w->uid,p));
        if(round<99) {
            p=sceCodecEngineAllocMemoryFromUnmapMemBlock(w->uid,1024,256);assert(p);
            assert(SceCodecEngine_pin_span(p,1024,&lease)==CODEC_SPAN_PINNED);
        }
    }
    return NULL;
}
int main(void)
{
    assert(!SceSysmem_init(NULL) && !SceCodecEngine_init());
    /* A caller budgets a 3 MiB pool for YUV conversion plus two references.
     * No explicit Sysmem option: natural alignment must leave room for the
     * subsequent MiB-aligned allocation inside the declared capacity. */
    void *natural_base;SceUID natural_memory=backing(&natural_base);
    SceUID natural_pool=sceCodecEngineOpenUnmapMemBlock(natural_base,3U<<20);assert(natural_pool>0);
    void *workspace=sceCodecEngineAllocMemoryFromUnmapMemBlock(natural_pool,960*544*3/2,1U<<18);
    void *pictures=sceCodecEngineAllocMemoryFromUnmapMemBlock(natural_pool,960*544*3,1U<<20);
    assert(workspace==natural_base && pictures==(unsigned char *)natural_base+(1U<<20));
    assert((uintptr_t)pictures+960*544*3<=(uintptr_t)natural_base+(3U<<20));
    assert(!sceCodecEngineFreeMemoryFromUnmapMemBlock(natural_pool,workspace));
    assert(!sceCodecEngineFreeMemoryFromUnmapMemBlock(natural_pool,pictures));
    assert(!sceCodecEngineCloseUnmapMemBlock(natural_pool) && !sceKernelFreeMemBlock(natural_memory));
    assert(SceCodecEngine_init()==-1);
    assert(module_get_func_export(0x469ab062,0xf0b4c892)==(void *)sceCodecEngineOpenUnmapMemBlock);
    assert(module_get_func_export(0x469ab062,0x95ea3b3e)==(void *)sceCodecEngineCloseUnmapMemBlock);
    assert(module_get_func_export(0x469ab062,0x1a3a53e5)==(void *)sceCodecEngineAllocMemoryFromUnmapMemBlock);
    assert(module_get_func_export(0x469ab062,0x6a31831d)==(void *)sceCodecEngineFreeMemoryFromUnmapMemBlock);
    void *base;SceUID memory=backing(&base);
    assert(sceCodecEngineOpenUnmapMemBlock(NULL,256)==CERR_POINTER);
    assert(sceCodecEngineOpenUnmapMemBlock((unsigned char *)base+1,256)==CERR_ALIGNMENT);
    assert(sceCodecEngineOpenUnmapMemBlock(base,255)==CERR_SIZE);
    assert(sceCodecEngineOpenUnmapMemBlock(base,0)==CERR_SIZE);
    assert(sceCodecEngineOpenUnmapMemBlock((void *)(UINTPTR_MAX&~(uintptr_t)255),256)==CERR_SIZE);
    assert(sceCodecEngineOpenUnmapMemBlock((unsigned char *)base+(3U<<20),256)==CERR_POINTER);
    fail_metadata=true;assert(sceCodecEngineOpenUnmapMemBlock(base,1U<<20)==CERR_MEMORY);
    assert(!mprotect(base,4096,PROT_READ));
    assert(sceCodecEngineOpenUnmapMemBlock(base,4096)==CERR_POINTER);
    assert(!mprotect(base,4096,PROT_READ|PROT_WRITE));
    SceUID first=sceCodecEngineOpenUnmapMemBlock(base,1U<<20);assert(first>0 && first!=memory);
    assert(sceCodecEngineOpenUnmapMemBlock(base,1U<<20)==CERR_VALUE);
    assert(sceCodecEngineOpenUnmapMemBlock((unsigned char *)base+256,256)==CERR_VALUE);
    SceUID second=sceCodecEngineOpenUnmapMemBlock((unsigned char *)base+(1U<<20),1U<<20);assert(second>0 && second!=first);
    void *a=sceCodecEngineAllocMemoryFromUnmapMemBlock(first,257,1U<<20);assert(a==base);
    void *b=sceCodecEngineAllocMemoryFromUnmapMemBlock(first,1,0);assert(b==(unsigned char *)base+512);
    assert(!sceCodecEngineAllocMemoryFromUnmapMemBlock(-1,1,256));
    assert(!sceCodecEngineAllocMemoryFromUnmapMemBlock(first,UINT32_MAX,256));
    assert(!sceCodecEngineAllocMemoryFromUnmapMemBlock(first,1,257));
    assert(sceCodecEngineFreeMemoryFromUnmapMemBlock(second,a)==CERR_POINTER);
    assert(sceCodecEngineFreeMemoryFromUnmapMemBlock(first,(unsigned char *)a+1)==CERR_POINTER);
    SceCodecEngineLease lease={0};
    assert(SceCodecEngine_pin_span((unsigned char *)base+256,256,&lease)==CODEC_SPAN_PINNED);
    assert(sceCodecEngineFreeMemoryFromUnmapMemBlock(first,a)==CERR_VALUE);
    assert(sceCodecEngineCloseUnmapMemBlock(first)==CERR_VALUE);
    assert(SceCodecEngine_finish()==-1);
    assert(sceCodecEngineAllocMemoryFromUnmapMemBlock(second,256,256));
    assert(!sceKernelFreeMemBlock(memory) && atomic_load(&mappings)==1);
    memset(a,0xa5,257);assert(SceCodecEngine_unpin_span(&lease));
    assert(!SceCodecEngine_unpin_span(&lease));
    assert(!sceCodecEngineFreeMemoryFromUnmapMemBlock(first,a));
    assert(sceCodecEngineFreeMemoryFromUnmapMemBlock(first,a)==CERR_POINTER);
    assert(SceCodecEngine_pin_span(a,1,&lease)==CODEC_SPAN_INVALID);
    assert(SceCodecEngine_pin_span(&memory,sizeof(memory),&lease)==CODEC_SPAN_NOT_OWNED);
    assert(!sceCodecEngineCloseUnmapMemBlock(first) && atomic_load(&mappings)==1);
    assert(!sceCodecEngineCloseUnmapMemBlock(second) && !atomic_load(&mappings));
    assert(sceCodecEngineCloseUnmapMemBlock(first)==CERR_VALUE);
    assert(!sceCodecEngineAllocMemoryFromUnmapMemBlock(first,256,256));
    assert(!SceCodecEngine_finish());
    assert(!SceCodecEngine_init());
    memory=backing(&base);first=sceCodecEngineOpenUnmapMemBlock(base,3U<<20);assert(first>0);
    assert(!pthread_barrier_init(&ready,NULL,9) && !pthread_barrier_init(&proceed,NULL,9));
    Worker workers[8];pthread_t threads[8];
    for(unsigned i=0;i<8;++i){workers[i]=(Worker){first,i+1};assert(!pthread_create(&threads[i],NULL,worker,&workers[i]));}
    pthread_barrier_wait(&ready);
    assert(sceCodecEngineCloseUnmapMemBlock(first)==CERR_VALUE && SceCodecEngine_finish()==-1);
    assert(!sceKernelFreeMemBlock(memory) && atomic_load(&mappings)==1);
    pthread_barrier_wait(&proceed);
    for(unsigned i=0;i<8;++i)assert(!pthread_join(threads[i],NULL));
    assert(!pthread_barrier_destroy(&ready) && !pthread_barrier_destroy(&proceed));
    assert(!SceCodecEngine_finish() && !atomic_load(&mappings));
    assert(!SceCodecEngine_finish());
    memory=backing(&base);
    assert(sceCodecEngineOpenUnmapMemBlock(base,256)==CERR_VALUE); /* Closed service must not leak a backing reference. */
    assert(!SceCodecEngine_init());
    SceUID many[256];
    for(unsigned i=0;i<256;++i) {
        many[i]=sceCodecEngineOpenUnmapMemBlock((unsigned char *)base+256*i,256);
        assert(many[i]>0);
    }
    assert(sceCodecEngineOpenUnmapMemBlock((unsigned char *)base+65536,256)==CERR_MEMORY);
    for(unsigned i=0;i<256;++i)assert(!sceCodecEngineCloseUnmapMemBlock(many[i]));
    first=sceCodecEngineOpenUnmapMemBlock(base,256);assert(first>0);
    assert(!sceCodecEngineCloseUnmapMemBlock(first));
    assert(!sceKernelFreeMemBlock(memory) && !atomic_load(&mappings));
    assert(!SceCodecEngine_finish() && !SceSysmem_finish());
    puts("Codec engine: four typed NIDs, real UID pools, failure rollback, permission/overlap checks, retained backing, leases and eight concurrent clients passed.");
}
