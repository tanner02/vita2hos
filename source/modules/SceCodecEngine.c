#include <stdlib.h>
#include <stdatomic.h>
#include <inttypes.h>
#include <switch.h>
#include "module.h"
#include "guest_memory.h"
#include "media_probe.h"
#include "modules/SceSysmem.h"
#include "modules/SceCodecEngine.h"
#define CERR_POINTER ((int)0x80600000)
#define CERR_SIZE ((int)0x80600001)
#define CERR_ALIGNMENT ((int)0x80600002)
#define CERR_MEMORY ((int)0x80600007)
#define CERR_VALUE ((int)0x80600009)
#define CODEC_POOL_LIMIT 256U
struct CodecEnginePool {
    CodecEnginePool *next;
    SceUID uid;
    CodecPool storage;
    SceSysmemLease backing;
};
static Mutex codec_guard;
static CodecEnginePool *pools;
static unsigned pool_count;
static bool running;
static atomic_uint trace_counts[4];
static void trace(unsigned op,SceUID uid,const void *pointer,uint32_t size,uint32_t alignment,uintptr_t result)
{
    if(!media_probe_active())return;
    unsigned n=atomic_load_explicit(&trace_counts[op],memory_order_relaxed);
    while(n<4)if(atomic_compare_exchange_weak_explicit(&trace_counts[op],&n,n+1,memory_order_relaxed,memory_order_relaxed)) {
        media_probe_record("CODEC_POOL_RESULT op=%u uid=%d pointer=%p size=%u alignment=%u result=0x%08" PRIxPTR,
            op,(int)uid,pointer,size,alignment,result);break;
    }
}
static CodecEnginePool **find(SceUID uid)
{
    CodecEnginePool **slot=&pools;
    while(*slot && (*slot)->uid!=uid)slot=&(*slot)->next;
    return slot;
}
static bool intersects(const void *a,uint32_t as,const void *b,uint32_t bs)
{return (uintptr_t)a<(uintptr_t)b+bs && (uintptr_t)b<(uintptr_t)a+as;}
int SceCodecEngine_init(void)
{
    mutexLock(&codec_guard);int result=running || pools?-1:0;
    if(!result)running=true;
    mutexUnlock(&codec_guard);return result;
}
EXPORT(SceCodecEngineUser,0xF0B4C892,SceUID,sceCodecEngineOpenUnmapMemBlock,void *base,uint32_t size)
{
    CodecPool storage={0};CodecPoolResult valid=codec_pool_init(&storage,base,size);
    int result=valid==CODEC_POOL_INVALID_POINTER?CERR_POINTER:valid==CODEC_POOL_INVALID_ALIGNMENT?CERR_ALIGNMENT:valid?CERR_SIZE:0;
    CodecEnginePool *entry=NULL;
    if(!result) {
        entry=calloc(1,sizeof(*entry));
        if(!entry)result=CERR_MEMORY;
        else if(!SceSysmem_acquire_span(base,size,&entry->backing))result=CERR_POINTER;
        else if(!guest_memory_range(base,size,GUEST_MEMORY_READ|GUEST_MEMORY_WRITE))result=CERR_POINTER;
    }
    if(!result) {
        mutexLock(&codec_guard);
        if(!running)result=CERR_VALUE;
        else if(pool_count>=CODEC_POOL_LIMIT)result=CERR_MEMORY;
        else {
            for(CodecEnginePool *p=pools;p;p=p->next)
                if(intersects(base,size,p->storage.base,p->storage.size)){result=CERR_VALUE;break;}
            if(!result) {
                SceUID uid=SceSysmem_get_next_uid();
                if(uid<=0)result=CERR_MEMORY;
                else {entry->uid=uid;entry->storage=storage;entry->next=pools;pools=entry;++pool_count;result=uid;}
            }
        }
        mutexUnlock(&codec_guard);
    }
    if(result<=0 && entry) {SceSysmem_release_span(&entry->backing);free(entry);}
    trace(0,result>0?result:0,base,size,0,(uintptr_t)(intptr_t)result);return result;
}
EXPORT(SceCodecEngineUser,0x95EA3B3E,int,sceCodecEngineCloseUnmapMemBlock,SceUID uid)
{
    CodecEnginePool *retired=NULL;int result=CERR_VALUE;
    mutexLock(&codec_guard);CodecEnginePool **slot=find(uid);
    if(*slot && codec_pool_destroy(&(*slot)->storage)==CODEC_POOL_OK) {
        retired=*slot;*slot=retired->next;--pool_count;result=0;
    }
    mutexUnlock(&codec_guard);
    if(retired){SceSysmem_release_span(&retired->backing);free(retired);}
    trace(1,uid,NULL,0,0,(uintptr_t)(intptr_t)result);return result;
}
EXPORT(SceCodecEngineUser,0x1A3A53E5,void *,sceCodecEngineAllocMemoryFromUnmapMemBlock,SceUID uid,uint32_t size,uint32_t alignment)
{
    mutexLock(&codec_guard);CodecEnginePool *p=*find(uid);
    void *result=p?codec_pool_alloc(&p->storage,size,alignment):NULL;
    mutexUnlock(&codec_guard);trace(2,uid,result,size,alignment,(uintptr_t)result);return result;
}
EXPORT(SceCodecEngineUser,0x6A31831D,int,sceCodecEngineFreeMemoryFromUnmapMemBlock,SceUID uid,void *memory)
{
    int result=CERR_VALUE;mutexLock(&codec_guard);CodecEnginePool *p=*find(uid);
    if(p) {
        CodecPoolResult status=codec_pool_free(&p->storage,memory);
        result=status==CODEC_POOL_OK?0:status==CODEC_POOL_BUSY?CERR_VALUE:CERR_POINTER;
    }
    mutexUnlock(&codec_guard);trace(3,uid,memory,0,0,(uintptr_t)(intptr_t)result);return result;
}
SceCodecSpanResult SceCodecEngine_pin_span(const void *address,uint32_t size,SceCodecEngineLease *lease)
{
    if(!address || !size || size>UINTPTR_MAX-(uintptr_t)address || !lease || lease->owner ||
        lease->allocation.pool || lease->allocation.allocation)return CODEC_SPAN_INVALID;
    SceCodecSpanResult result=CODEC_SPAN_NOT_OWNED;
    mutexLock(&codec_guard);
    for(CodecEnginePool *p=pools;p;p=p->next) {
        if(!intersects(address,size,p->storage.base,p->storage.size))continue;
        result=CODEC_SPAN_INVALID;
        if(codec_pool_pin(&p->storage,address,size,&lease->allocation)) {
            lease->owner=p;result=CODEC_SPAN_PINNED;
        }
        break;
    }
    mutexUnlock(&codec_guard);return result;
}
bool SceCodecEngine_unpin_span(SceCodecEngineLease *lease)
{
    if(!lease || !lease->owner)return false;
    mutexLock(&codec_guard);bool result=codec_pool_unpin(&lease->allocation);
    if(result)lease->owner=NULL;
    mutexUnlock(&codec_guard);return result;
}
int SceCodecEngine_finish(void)
{
    mutexLock(&codec_guard);
    for(CodecEnginePool *p=pools;p;p=p->next)if(codec_pool_has_leases(&p->storage)) {
        mutexUnlock(&codec_guard);return -1;
    }
    CodecEnginePool *retired=pools;pools=NULL;pool_count=0;running=false;
    mutexUnlock(&codec_guard);
    while(retired) {
        CodecEnginePool *next=retired->next;codec_pool_destroy(&retired->storage);
        SceSysmem_release_span(&retired->backing);free(retired);retired=next;
    }
    return 0;
}
DECLARE_LIBRARY(SceCodecEngineUser,0x469AB062);
