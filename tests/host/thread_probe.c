#define _GNU_SOURCE
#define TEST_THREAD_RUNTIME
#define TEST_THREAD_RUNTIME_PTHREAD
#include <switch.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static char flag_path[512];
#define THREAD_PROBE_FLAG flag_path
#define THREAD_PROBE_DELAY_NS 1
#include "../../source/thread_probe.c"
static bool enabled=true,fail_create,fail_start,fail_join;
static unsigned creates,closes;
static atomic_uint samples,records,fatals,last_uid;
static bool fatal_sample;
bool media_probe_active(void){return enabled;}
void media_probe_record(const char *format,...)
{
    assert(strstr(format,"THREAD_CONTEXT_SAMPLE"));
    atomic_fetch_add(&records,1);
}
static void *launch_thread(void *argument)
{Thread *thread=argument;thread->entry(thread->argument);return NULL;}
Result threadCreate(Thread *thread,void (*entry)(void *),void *arg,void *stack,size_t size,int priority,int core)
{
    assert(!stack && size==0x10000 && priority==0x1c && core==-2);
    if(fail_create)return 1;
    *thread=(Thread){.entry=entry,.argument=arg};++creates;return 0;
}
Result threadStart(Thread *thread)
{if(fail_start)return 1;assert(!pthread_create(&thread->native,NULL,launch_thread,thread));thread->started=true;return 0;}
Result threadClose(Thread *thread)
{assert(!thread->started || thread->joined);++closes;return 0;}
Result waitSingle(Waiter waiter,uint64_t ns)
{
    assert(waiter.thread && !waiter.event && ns==500000000);
    if(fail_join)return 1;
    struct timespec until;clock_gettime(CLOCK_REALTIME,&until);until.tv_nsec+=ns;
    if(until.tv_nsec>=1000000000){++until.tv_sec;until.tv_nsec-=1000000000;}
    int rc=pthread_timedjoin_np(waiter.thread->native,NULL,&until);
    if(!rc)waiter.thread->joined=true;
    return rc;
}
void svcSleepThread(s64 ns)
{struct timespec delay={ns/1000000000,ns%1000000000};nanosleep(&delay,NULL);}
static int capture(uint32_t uid,NativeThreadSample *out)
{
    atomic_store(&last_uid,uid);atomic_fetch_add(&samples,1);
    *out=(NativeThreadSample){.paused=true,.read=true,.resumed=true,.guards_ok=true,.fatal=fatal_sample};return 0;
}
static void fatal(void){atomic_fetch_add(&fatals,1);}
static void await_count(atomic_uint *value,unsigned count)
{
    uint64_t start=armGetSystemTick();
    while(atomic_load(value)<count){assert(armGetSystemTick()-start<3000000000);usleep(1000);}
}
int main(void)
{
    char dir[]="/tmp/codex-thread-probe-XXXXXX";assert(mkdtemp(dir));
    assert(snprintf(flag_path,sizeof(flag_path),"%s/enabled",dir)>0);
    assert(!thread_probe_start(NULL,NULL));thread_probe_focus(7);assert(!thread_probe_finish() && !creates);
    FILE *flag=fopen(flag_path,"wb");assert(flag && !fclose(flag));
    enabled=false;assert(!thread_probe_start(capture,fatal));enabled=true;
    assert(thread_probe_start(NULL,fatal)==-1);
    fail_create=true;assert(thread_probe_start(capture,fatal)==-1);fail_create=false;
    fail_start=true;assert(thread_probe_start(capture,fatal)==-1 && creates==closes);fail_start=false;
    assert(thread_probe_start(capture,fatal)==1);thread_probe_focus(0);thread_probe_focus(7);thread_probe_focus(8);
    await_count(&records,3);assert(!thread_probe_finish() && atomic_load(&samples)==3 && atomic_load(&last_uid)==7);
    unsigned before=atomic_load(&records);fatal_sample=true;
    assert(thread_probe_start(capture,fatal)==1);thread_probe_focus(9);await_count(&fatals,1);
    assert(!thread_probe_finish() && atomic_load(&records)==before);fatal_sample=false;
    assert(thread_probe_start(capture,fatal)==1);fail_join=true;unsigned closed=closes;
    assert(thread_probe_finish()==-1 && closes==closed && running);
    assert(thread_probe_start(capture,fatal)==-1);
    fail_join=false;assert(!thread_probe_finish());
    for(unsigned i=0;i<8;++i) {assert(thread_probe_start(capture,fatal)==1);assert(!thread_probe_finish());thread_probe_focus(11);}
    assert(creates==closes && atomic_load(&samples)==4);
    assert(!unlink(flag_path) && !rmdir(dir));
    puts("Thread probe: opt-in gating, bounded three samples, first focus, fatal without logging, stop/join retention and cancellation cleanup passed.");
    return 0;
}
