#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codec_pool.h"
static bool fail_once;
static unsigned live;
static void *metadata_alloc(size_t size)
{
    if(fail_once){fail_once=false;return NULL;}
    void *p=malloc(size);if(p)++live;return p;
}
static void metadata_free(void *p){assert(p && live);--live;free(p);}
#define malloc metadata_alloc
#define free metadata_free
#include "../../source/codec_pool.c"
#undef malloc
#undef free

int main(void)
{
    unsigned char *memory=aligned_alloc(1U<<20,4U<<20);assert(memory);
    memset(memory,0xa5,4U<<20);unsigned char *base=memory+256;
    CodecPool pool={0};
    assert(codec_pool_init(NULL,base,4096)==CODEC_POOL_INVALID_POINTER);
    assert(codec_pool_init(&pool,NULL,4096)==CODEC_POOL_INVALID_POINTER);
    assert(codec_pool_init(&pool,base+1,4096)==CODEC_POOL_INVALID_ALIGNMENT);
    assert(codec_pool_init(&pool,base,0)==CODEC_POOL_INVALID_SIZE);
    assert(codec_pool_init(&pool,base,4095)==CODEC_POOL_INVALID_SIZE);
    assert(codec_pool_init(&pool,(void *)(UINTPTR_MAX&~(uintptr_t)255),256)==CODEC_POOL_INVALID_SIZE);
    assert(!pool.base && !pool.allocations);
    assert(codec_pool_init(&pool,base,3U<<20)==CODEC_POOL_OK);
    assert(codec_pool_init(&pool,base,4096)==CODEC_POOL_BUSY);
    assert(!codec_pool_alloc(&pool,0,256));
    assert(!codec_pool_alloc(&pool,UINT32_MAX,256));
    assert(!codec_pool_alloc(&pool,256,257));
    assert(!codec_pool_alloc(&pool,256,2U<<20));
    assert(!codec_pool_alloc(&pool,256,UINT32_MAX));
    void *a=codec_pool_alloc(&pool,1,1U<<20);assert(a==memory+(1U<<20));
    void *b=codec_pool_alloc(&pool,257,0);assert(b==base);
    void *c=codec_pool_alloc(&pool,1,7);assert(c==base+512);
    assert(codec_pool_free(&pool,(unsigned char *)b+1)==CODEC_POOL_INVALID_POINTER);
    assert(codec_pool_free(&pool,NULL)==CODEC_POOL_INVALID_POINTER);
    assert(codec_pool_free(&pool,memory)==CODEC_POOL_INVALID_POINTER);
    assert(codec_pool_free(&pool,base+(3U<<20))==CODEC_POOL_INVALID_POINTER);
    assert(codec_pool_free(&pool,b)==CODEC_POOL_OK);
    assert(codec_pool_free(&pool,b)==CODEC_POOL_INVALID_POINTER);
    assert(codec_pool_free(&pool,c)==CODEC_POOL_OK);
    assert(codec_pool_free(&pool,a)==CODEC_POOL_OK);
    a=codec_pool_alloc(&pool,3U<<20,256);assert(a==base);
    assert(!codec_pool_alloc(&pool,1,256));
    assert(codec_pool_destroy(&pool)==CODEC_POOL_OK && !live);

    assert(codec_pool_init(&pool,base,16384)==CODEC_POOL_OK);
    void *blocks[64];
    for(unsigned i=0;i<64;++i){blocks[i]=codec_pool_alloc(&pool,i+1,256);assert(blocks[i]==base+256*i);}
    assert(!codec_pool_alloc(&pool,1,256));
    for(unsigned i=0;i<64;i+=2)assert(codec_pool_free(&pool,blocks[i])==CODEC_POOL_OK);
    assert(!codec_pool_alloc(&pool,257,256)); /* separated holes cannot overlap live blocks */
    assert(codec_pool_free(&pool,blocks[1])==CODEC_POOL_OK);
    a=codec_pool_alloc(&pool,512,256);assert(a==base);
    assert(codec_pool_destroy(&pool)==CODEC_POOL_OK && !live);

    assert(codec_pool_init(&pool,base,4096)==CODEC_POOL_OK);
    fail_once=true;assert(!codec_pool_alloc(&pool,1024,256) && !live);
    a=codec_pool_alloc(&pool,1024,256);assert(a==base);
    fail_once=true;assert(!codec_pool_alloc(&pool,1024,256) && live==1);
    CodecPoolLease first={0},second={0};
    assert(!codec_pool_pin(&pool,base+1023,2,&first));
    assert(!codec_pool_pin(&pool,base+1024,1,&first));
    assert(!codec_pool_pin(&pool,base,0,&first));
    assert(codec_pool_pin(&pool,base+256,512,&first));
    assert(!codec_pool_pin(&pool,base,256,&first)); /* do not overwrite an active lease */
    assert(codec_pool_pin(&pool,base,1024,&second));
    assert(codec_pool_free(&pool,a)==CODEC_POOL_BUSY);
    assert(codec_pool_destroy(&pool)==CODEC_POOL_BUSY && live==1);
    b=codec_pool_alloc(&pool,1024,256);assert(b==base+1024);
    assert(codec_pool_free(&pool,b)==CODEC_POOL_OK);
    assert(codec_pool_unpin(&first));assert(!codec_pool_unpin(&first));
    assert(codec_pool_free(&pool,a)==CODEC_POOL_BUSY);
    assert(codec_pool_unpin(&second));assert(codec_pool_free(&pool,a)==CODEC_POOL_OK);
    assert(!codec_pool_pin(&pool,a,1,&first));
    assert(codec_pool_destroy(&pool)==CODEC_POOL_OK && !live);
    assert(codec_pool_destroy(&pool)==CODEC_POOL_OK);
    assert(!codec_pool_alloc(&pool,1,256));
    for(unsigned i=0;i<(4U<<20);++i)assert(memory[i]==0xa5);
    free(memory);
    puts("Codec pool: exact absolute alignment, rounding, holes/coalescing, overflow, OOM rollback, leases and untouched caller storage passed.");
}
