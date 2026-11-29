#include <assert.h>
#include <pthread.h>
#include <string.h>
#include "media_perf.h"

static bool enabled;
static unsigned reports,logs;
static char report[512];
bool media_probe_active(void) {return enabled;}
void media_probe_record(const char *format,...)
{
    va_list args;va_start(args,format);vsnprintf(report,sizeof(report),format,args);va_end(args);++reports;
}
void log_printf(const char *format,...) {(void)format;++logs;}
static MediaPerfBudget concurrent;
static atomic_uint successes;
static void *claim_many(void *unused)
{
    (void)unused;
    for(unsigned i=0;i<1000;i++) {
        unsigned call;
        if(media_perf_claim(&concurrent,1,2,true,&call))atomic_fetch_add(&successes,1);
    }
    return NULL;
}
int main(void)
{
    MediaPerfBudget budget={0};unsigned call=99;
    assert(!media_perf_begin());
    assert(!media_perf_claim(&budget,0,100000000,true,&call));
    assert(call==99 && !atomic_load(&budget.calls) && !atomic_load(&budget.records));
    enabled=true;assert(media_perf_begin());assert(!media_perf_tick(0));
    assert(media_perf_us(1,10001)==10);
    for(unsigned i=1;i<=4;i++){assert(media_perf_claim(&budget,1,2,false,&call));assert(call==i);}
    assert(!media_perf_claim(&budget,1,10000000,false,&call)); /* just below 10 ms */
    assert(media_perf_claim(&budget,1,10000001,false,&call));
    assert(media_perf_claim(&budget,1,2,true,&call));
    while(atomic_load(&budget.calls)<127)assert(!media_perf_claim(&budget,1,2,false,&call));
    assert(media_perf_claim(&budget,1,2,false,&call) && call==128);
    pthread_t workers[8];
    for(unsigned i=0;i<8;i++)assert(!pthread_create(&workers[i],NULL,claim_many,NULL));
    for(unsigned i=0;i<8;i++)assert(!pthread_join(workers[i],NULL));
    assert(atomic_load(&successes)==16 && atomic_load(&concurrent.records)==16);
    assert(atomic_load(&concurrent.calls)==8000);
    media_perf_record("test value=%u",42u);
    assert(reports==1 && logs==1 && !strcmp(report,"test value=42"));
    char oversized[600];memset(oversized,'x',sizeof(oversized)-1);oversized[sizeof(oversized)-1]=0;
    media_perf_record("%s",oversized);assert(reports==1 && logs==1);
    puts("media_perf: PASS (disabled, timing, sampling, concurrent cap, formatting)");
}
