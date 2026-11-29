/* Native import/callback ABI and ownership batch. Original structural data. */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include "modules/SceMp4.h"
#include "owned_fixture.h"
#define ASSET "app0:/mp4-owned-fixture.bin"
#ifdef LEAK_TEST
#define REPORT "app0:/mp4-open-leak-v1.txt"
#define HEADER "mp4-open-leak-v1\n"
#else
#define REPORT "app0:/mp4-open-probe-v2.txt"
#define HEADER "mp4-open-probe-v2\n"
#endif
#define CANARY UINT32_C(0x5d9c271a)
static struct {uint32_t before[64];unsigned char data[262144];uint32_t after[64];} pool __attribute__((aligned(256)));
static unsigned pool_live,allocations,frees,last_size,last_alignment,failed,passes;
static bool exit_expected;
static int report_fd=-1;
typedef struct {
    const unsigned char *data;unsigned size;uint64_t base;
    unsigned opens,closes,reads,high_reads,nested,bad;
    int open_error,close_error;bool reenter;
} Source;
static Source source;
#ifndef VITA2HOS_PROBE_HOST
void *memcpy(void *p,const void *q,size_t n){unsigned char *d=p;const unsigned char *s=q;for(size_t i=0;i<n;++i)d[i]=s[i];return p;}
void *memset(void *p,int v,size_t n){unsigned char *d=p;for(size_t i=0;i<n;++i)d[i]=(unsigned char)v;return p;}
#endif
static int write_all(int fd,const void *data,unsigned size)
{
    const unsigned char *p=data;
    while(size){int n=sceIoWrite(fd,p,size);if(n<=0 || (unsigned)n>size)return -1;p+=n;size-=(unsigned)n;}
    return 0;
}
static void record(const char *tag,int good,uint32_t detail)
{
    char text[128];unsigned n=0;const char *state=good?"PASS ":"FAIL ";
    while(*state)text[n++]=*state++;
    while(*tag && n<100)text[n++]=*tag++;
    text[n++]=' ';text[n++]='0';text[n++]='x';
    for(unsigned i=0;i<8;++i)text[n++]="0123456789abcdef"[(detail>>(28-4*i))&15];
    text[n++]='\n';
    int io=write_all(report_fd,text,n);
    if(!good || io)++failed;else ++passes;
}
static int guards(void)
{
    for(unsigned i=0;i<64;++i)if(pool.before[i]!=CANARY || pool.after[i]!=CANARY)return 0;
    return 1;
}
static int cb_open(void *object,const char *path)
{
    Source *s=object;(void)path;++s->opens;
    if(s->reenter){uint32_t h=sceMp4OpenFile(ASSET,NULL,NULL,0,0,0,0);if(!h || sceMp4CloseFile(h))++s->bad;else ++s->nested;}
    return s->open_error;
}
static int cb_close(void *object)
{
    Source *s=object;++s->closes;
    if(exit_expected)record("unexpected_close_after_exit",0,s->closes);
    return s->close_error;
}
static uint64_t cb_size(void *object){Source *s=object;return s->base+s->size;}
static int cb_read(void *object,uint8_t *data,uint64_t offset,uint32_t size)
{
    Source *s=object;++s->reads;const unsigned char *input;uint64_t available;
    if(s->base && offset<s->base) {
        if(offset>=sizeof(sparse_prefix)) {
            uint64_t gap=s->base-offset;unsigned n=size>5?5:size;
            if(n>gap)n=(unsigned)gap;
            memset(data,0,n);return (int)n;
        }
        input=sparse_prefix+(unsigned)offset;available=sizeof(sparse_prefix)-offset;
    } else {
        uint64_t at=offset-s->base;
        if(at>s->size){++s->bad;return -1;}
        input=s->data+(unsigned)at;available=s->size-at;
        if(offset>>32)++s->high_reads;
    }
    unsigned n=size>5?5:size;if(n>available)n=(unsigned)available;
    memcpy(data,input,n);return (int)n;
}
static void *cb_allocate(void *object,uint32_t alignment,uint32_t size)
{
    (void)object;last_size=size;last_alignment=alignment;
    if(pool_live || !alignment || (alignment&(alignment-1)) || alignment>256 || size>sizeof(pool.data))return NULL;
    pool_live=1;++allocations;memset(pool.data,0xa5,sizeof(pool.data));return pool.data;
}
static void cb_free(void *object,void *data)
{
    (void)object;
    if(exit_expected)record("unexpected_free_after_exit",0,0);
    if(!pool_live || data!=pool.data){++failed;return;}
    pool_live=0;++frees;
}
static void setup(const unsigned char *data,unsigned size,uint64_t base)
{
    memset(&source,0,sizeof(source));source.data=data;source.size=size;source.base=base;
}
static int write_fixture(void)
{
    int fd=sceIoOpen(ASSET,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);if(fd<0)return -1;
    int result=write_all(fd,owned_fixture,sizeof(owned_fixture));if(sceIoClose(fd)<0)result=-1;return result;
}
#define REQUIRE(tag,good,detail) do{int ok=(good);record(tag,ok,(uint32_t)(detail));if(!ok)goto finish;}while(0)
int module_start(unsigned argc,const void *argv)
{
    (void)argc;(void)argv;uint32_t h=0,first=0,held[16]={0};int rc;
    report_fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|SCE_O_TRUNC,0666);if(report_fd<0)return -1;
    if(write_all(report_fd,HEADER,sizeof(HEADER)-1)){sceIoClose(report_fd);return -1;}
    for(unsigned i=0;i<64;++i)pool.before[i]=pool.after[i]=CANARY;
    SceAvPlayerFileReplacement io={&source,cb_open,cb_close,cb_read,cb_size};
    Mp4Allocator allocator={NULL,cb_allocate,cb_free};
#ifdef LEAK_TEST
    (void)rc;(void)first;(void)held;
    (void)fragment_fixture;(void)sparse_fixture;
    REQUIRE("fixture_write",!write_fixture(),sizeof(owned_fixture));
    setup(owned_fixture,sizeof(owned_fixture),0);
    h=sceMp4OpenFile("owned-memory",&io,&allocator,7,8,9,10);
    REQUIRE("leak_open",h && (int32_t)h>0,h);
    REQUIRE("leak_before_exit",pool_live && allocations==1 && !frees && source.opens==1 && !source.closes && guards(),allocations);
    exit_expected=true;
    /* Keep the descriptor usable if a broken host teardown invokes a guest
     * callback after this exit request. Horizon closes it with the process. */
    sceKernelExitProcess(failed?1:0);return failed?1:0;
#else
    uint32_t count=0;uint64_t duration=0;
    REQUIRE("null_path",!sceMp4OpenFile(NULL,NULL,NULL,0,0,0,0),0);
    SceAvPlayerFileReplacement bad=io;bad.readOffset=(SceAvPlayerReadOffsetFile)(uintptr_t)1;
    REQUIRE("invalid_callback",!sceMp4OpenFile("owned-memory",&bad,&allocator,0,0,0,0),0);
    Mp4Allocator bad_allocator={NULL,NULL,NULL};
    REQUIRE("invalid_allocator",!sceMp4OpenFile("owned-memory",&io,&bad_allocator,0,0,0,0),0);
    REQUIRE("fixture_write",!write_fixture(),sizeof(owned_fixture));
    h=sceMp4OpenFile(ASSET,NULL,NULL,0,0,0,0);first=h;REQUIRE("default_open",h && (int32_t)h>0,h);
    REQUIRE("default_start",!sceMp4StartFileStreaming(h,&count,&duration) && count==1 && duration==200,count);
    rc=sceMp4CloseFile(h);REQUIRE("default_close",rc==0,rc);h=0;
    REQUIRE("stale_handle",sceMp4CloseFile(first)<0,first);
    setup(owned_fixture,sizeof(owned_fixture),0);source.reenter=true;
    h=sceMp4OpenFile("owned-memory",&io,&allocator,0x11111111,0x22222222,0x33333333,0x44444444);
    REQUIRE("callback_open",h && (int32_t)h>0 && h!=first,h);
    REQUIRE("callback_abi",source.opens==1 && !source.reads && source.nested==1 && !source.bad && pool_live && last_size && last_alignment,source.opens);
    REQUIRE("callback_start",!sceMp4StartFileStreaming(h,&count,&duration) && count==1 && duration==200 && source.reads && !source.bad,source.reads);
    rc=sceMp4CloseFile(h);REQUIRE("callback_close",rc==0,rc);h=0;
    REQUIRE("callback_cleanup",source.closes==1 && !pool_live && allocations==frees && guards(),frees);
    setup(sparse_fixture,sizeof(sparse_fixture),UINT64_C(0x100000000));
    h=sceMp4OpenFile("owned-sparse",&io,&allocator,0,0,0,0);REQUIRE("wide_open",h && (int32_t)h>0,h);
    REQUIRE("wide_start",!sceMp4StartFileStreaming(h,&count,&duration) && count==1 && duration==200,count);
    REQUIRE("wide_callbacks",source.high_reads && !source.bad,source.high_reads);
    rc=sceMp4CloseFile(h);REQUIRE("wide_close",rc==0,rc);h=0;
    REQUIRE("wide_cleanup",source.closes==1 && !pool_live && allocations==frees && guards(),frees);
    setup(fragment_fixture,sizeof(fragment_fixture),0);
    h=sceMp4OpenFile("owned-fragment",&io,&allocator,0,0,0,0);
    REQUIRE("fragment_open",h && source.opens==1 && !source.reads && !source.closes,h);
    count=0x12345678;duration=0;
    REQUIRE("reject_fragmented",sceMp4StartFileStreaming(h,&count,&duration)<0 && count==0x12345678 && duration==UINT64_MAX,duration);
    rc=sceMp4CloseFile(h);h=0;
    REQUIRE("fragment_cleanup",rc==0 && source.closes==1 && !pool_live && allocations==frees,source.closes);
    setup(owned_fixture,sizeof(owned_fixture),0);source.open_error=-1;
    h=sceMp4OpenFile("owned-error",&io,&allocator,0,0,0,0);
    REQUIRE("reject_open_rollback",!h && source.opens==1 && !source.closes && !pool_live && allocations==frees,source.closes);
    setup(owned_fixture,sizeof(owned_fixture),0);source.close_error=-1;
    h=sceMp4OpenFile("owned-close-error",&io,&allocator,0,0,0,0);
    REQUIRE("close_failure",h && sceMp4CloseFile(h)<0 && sceMp4CloseFile(h)<0,h);h=0;
    REQUIRE("failure_cleanup",source.closes==1 && !pool_live && allocations==frees && guards(),frees);
    for(unsigned i=0;i<16;++i) {held[i]=sceMp4OpenFile(ASSET,NULL,NULL,0,0,0,0);if(!held[i]){record("capacity_open",0,i);goto finish;}}
    REQUIRE("capacity",!sceMp4OpenFile(ASSET,NULL,NULL,0,0,0,0),16);
    for(unsigned i=0;i<16;++i){rc=sceMp4CloseFile(held[i]);if(rc){record("capacity_close",0,rc);goto finish;}held[i]=0;}
    REQUIRE("capacity_cleanup",!pool_live && allocations==frees,16);
    REQUIRE("guards",guards(),0);
    record("batch_complete",!failed,passes);
#endif
finish:
    if(h)sceMp4CloseFile(h);
    for(unsigned i=0;i<16;++i)if(held[i])sceMp4CloseFile(held[i]);
    if(report_fd>=0 && sceIoClose(report_fd)<0)++failed;
    report_fd=-1;sceKernelExitProcess(failed?1:0);return failed?1:0;
}
