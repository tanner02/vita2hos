#define TEST_THREADED_MUTEX
#include <assert.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "module.h"
#undef EXPORT
#undef DECLARE_LIBRARY
#define EXPORT(library,nid,type,name,...) type name(__VA_ARGS__)
#define DECLARE_LIBRARY(library,nid)
#include "../../source/modules/SceAvcodec.c"

static bool enabled;
static pthread_mutex_t record_lock=PTHREAD_MUTEX_INITIALIZER;
static unsigned counts[2];
bool media_probe_active(void){return enabled;}
void log_printf(const char *format,...){(void)format;}
void media_probe_record(const char *format,...)
{
    char line[512];va_list args;va_start(args,format);
    int n=vsnprintf(line,sizeof(line),format,args);va_end(args);
    assert(n>0 && (size_t)n<sizeof(line));
    unsigned nid,r0,r1,r2,r3,result;uintptr_t caller;
    assert(sscanf(line,"AVC_LEGACY_RESULT nid=0x%x r0=0x%x r1=0x%x r2=0x%x r3=0x%x caller=0x%" SCNxPTR " result=0x%x",
        &nid,&r0,&r1,&r2,&r3,&caller,&result)==7);
    assert(r0==0xdead0001U && r1==0xdead0002U && r2==0xdead0003U && r3==0xdead0004U);
    assert(caller && result==0x8062080cU);
    assert(nid==0x230a78ffU || nid==0x6731bb2dU);
    assert(!pthread_mutex_lock(&record_lock));++counts[nid==0x6731bb2dU];
    assert(!pthread_mutex_unlock(&record_lock));
}
static void *invoke(void *unused)
{
    (void)unused;
    for(unsigned i=0;i<1024;++i) {
        assert(sceVideodecInitLibraryWithUnmapMem(0xdead0001U,0xdead0002U,0xdead0003U,0xdead0004U)==(int)0x8062080c);
        assert(sceVideodecQueryMemSize(0xdead0001U,0xdead0002U,0xdead0003U,0xdead0004U)==(int)0x8062080c);
    }
    return NULL;
}
int main(void)
{
    invoke(NULL);assert(!counts[0] && !counts[1]);
    enabled=true;pthread_t threads[16];
    for(unsigned i=0;i<16;++i)assert(!pthread_create(&threads[i],NULL,invoke,NULL));
    for(unsigned i=0;i<16;++i)assert(!pthread_join(threads[i],NULL));
    assert(counts[0]==4 && counts[1]==4);
    enabled=false;invoke(NULL);assert(counts[0]==4 && counts[1]==4);
    puts("Legacy AVC trace: opt-in, exact raw arguments/errors, no pointer reads and concurrent per-export bounds passed.");
}
