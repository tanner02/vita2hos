#define _POSIX_C_SOURCE 200809L
#define TEST_THREADED_MUTEX
#define TEST_THREAD_RUNTIME
#define TEST_THREAD_RUNTIME_PTHREAD
#define TEST_FIXED_MEMORY
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <time.h>
#include <switch.h>
#include "uam_shader_cache.h"

static char directory[512],bypass[512];
#define GXM_COMPILED_CACHE_DIRECTORY directory
#define GXM_COMPILED_CACHE_BYPASS bypass
#include "../../source/gxm_compiled_cache.c"

static pthread_mutex_t done_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t done_changed=PTHREAD_COND_INITIALIZER;
static bool done,fail_create,fail_start,fail_close,force_timeout,fail_wait;
static unsigned closes;
static uint64_t test_allowed_mask;
static Result test_info_result,test_set_result;
static unsigned info_calls,set_calls,start_calls;
static Handle set_handle;
static s32 set_preferred;
static u64 set_mask;
static void *native_entry(void *p)
{
    Thread *t=p;t->entry(t->argument);
    assert(!pthread_mutex_lock(&done_lock));done=true;
    assert(!pthread_cond_broadcast(&done_changed));assert(!pthread_mutex_unlock(&done_lock));
    return NULL;
}
Result threadCreate(Thread *t,void (*entry)(void *),void *arg,void *stack,size_t size,int priority,int cpu)
{
    (void)stack;assert(size==0x10000 && priority==0x3b && cpu==-2);
    if(fail_create)return 1;
    *t=(Thread){.entry=entry,.argument=arg,.handle=0x4567};return 0;
}
Result threadStart(Thread *t)
{
    if(fail_start)return 1;
    ++start_calls;
    done=false;assert(!pthread_create(&t->native,NULL,native_entry,t));t->started=true;return 0;
}
Result svcGetInfo(uint64_t *out,u32 id,Handle handle,uint64_t sub_id)
{
    assert(start_calls==0);++info_calls;assert(id==InfoType_CoreMask && handle==CUR_PROCESS_HANDLE && !sub_id);
    if(!test_info_result)*out=test_allowed_mask;
    return test_info_result;
}
Result v2h_native_set_thread_core_mask(Handle handle,s32 preferred,u64 mask)
{
    assert(start_calls==0);++set_calls;set_handle=handle;set_preferred=preferred;set_mask=mask;return test_set_result;
}
Result threadClose(Thread *t)
{
    if(fail_close)return 1;
    if(t->started){assert(!t->joined && !pthread_join(t->native,NULL));t->joined=true;}
    ++closes;return 0;
}
Result waitSingle(Waiter waiter,uint64_t ns)
{
    assert(waiter.thread && ns==1000000000ULL);
    if(force_timeout)return 1;
    struct timespec until;assert(!clock_gettime(CLOCK_REALTIME,&until));++until.tv_sec;
    assert(!pthread_mutex_lock(&done_lock));int result=0;
    while(!done && !result)result=pthread_cond_timedwait(&done_changed,&done_lock,&until);
    assert(!pthread_mutex_unlock(&done_lock));return result?1:0;
}
static unsigned wait_serial;
static uint64_t observed_wait_ns,fake_tick;
static bool fake_time;
static uint64_t cache_tick(void)
{return fake_time?__atomic_load_n(&fake_tick,__ATOMIC_SEQ_CST):armGetSystemTick();}
static Result queue_wait(CondVar *c,Mutex *m,uint64_t ns)
{
    __atomic_store_n(&observed_wait_ns,ns,__ATOMIC_SEQ_CST);
    __atomic_add_fetch(&wait_serial,1,__ATOMIC_SEQ_CST);
    return fail_wait?1:condvarWaitTimeout(c,m,ns);
}
static pthread_mutex_t read_gate=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t read_changed=PTHREAD_COND_INITIALIZER;
static bool block_read,read_entered;
static bool controlled_load(const char *dir,const char *revision,uint32_t stage,
                            const char *source,uint32_t capacity,void **data,uint32_t *size)
{
    assert(!pthread_mutex_lock(&read_gate));
    if(block_read) {
        read_entered=true;assert(!pthread_cond_broadcast(&read_changed));
        while(block_read)assert(!pthread_cond_wait(&read_changed,&read_gate));
    }
    assert(!pthread_mutex_unlock(&read_gate));
    return gxm_cache_load_owned(dir,revision,stage,source,capacity,data,size);
}

static pthread_mutex_t backend_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t backend_changed=PTHREAD_COND_INITIALIZER;
static bool hold_backend,backend_entered;
static void controlled_store(const char *revision,uint32_t stage,const char *source,const void *data,uint32_t size)
{
    /* Hold the original writer mutex to catch accidental use of its locked
     * reader. The asynchronous adapter's disk reader must remain independent. */
    mutexLock(&cache_lock);
    assert(!pthread_mutex_lock(&backend_lock));backend_entered=true;
    assert(!pthread_cond_broadcast(&backend_changed));
    while(hold_backend)assert(!pthread_cond_wait(&backend_changed,&backend_lock));
    assert(!pthread_mutex_unlock(&backend_lock));mutexUnlock(&cache_lock);
    gxm_compiled_cache_store(revision,stage,source,data,size);
}
static bool fail_alloc;
static void *queue_alloc(size_t n){return fail_alloc?NULL:malloc(n);}
#define GXM_ASYNC_MAX_BYTES 2048U
#define GXM_ASYNC_MAX_JOBS 4U
#define malloc queue_alloc
#define gxm_compiled_cache_store controlled_store
#define condvarWaitTimeout queue_wait
#define KERNELRESULT(description) 0xEA01U
#define armGetSystemTick cache_tick
#define gxm_cache_load_owned controlled_load
#define V2H_CACHE_NATIVE_AFFINITY_TEST 1
#include "../../source/gxm_cache_async.c"
#undef V2H_CACHE_NATIVE_AFFINITY_TEST
#undef gxm_cache_load_owned
#undef armGetSystemTick
#undef KERNELRESULT
#undef condvarWaitTimeout
#undef gxm_compiled_cache_store
#undef malloc

/* Structural cache payload only; this is never submitted as GPU code. */
static void binary(unsigned char *p,unsigned n,unsigned salt)
{
    assert(n>=32);memset(p,0,n);memcpy(p,"DKSH",4);
    p[4]=24;p[8]=32;
    for(unsigned i=0;i<4;++i)p[12+i]=(unsigned char)((n-32)>>(i*8));
    for(unsigned i=16;i<n;++i)p[i]=(unsigned char)(i*131+salt);
    assert(uam_dksh_valid(p,n));
}
static void hold(void)
{
    assert(!pthread_mutex_lock(&backend_lock));hold_backend=true;backend_entered=false;
    assert(!pthread_mutex_unlock(&backend_lock));
}
static void entered(void)
{
    assert(!pthread_mutex_lock(&backend_lock));
    while(!backend_entered)assert(!pthread_cond_wait(&backend_changed,&backend_lock));
    assert(!pthread_mutex_unlock(&backend_lock));
}
static void release(void)
{
    assert(!pthread_mutex_lock(&backend_lock));hold_backend=false;
    assert(!pthread_cond_broadcast(&backend_changed));assert(!pthread_mutex_unlock(&backend_lock));
}
static V2hGxpCacheStats snapshot(void)
{V2hGxpCacheStats s;v2h_gxp_cache_stats(&s);return s;}
static void pause_tick(void)
{const struct timespec delay={0,1000000};assert(!nanosleep(&delay,NULL));}
static void idle(void)
{
    for(unsigned i=0;i<2000;++i){if(!snapshot().jobs)return;pause_tick();}
    assert(!"writer did not drain");
}
static void expect(const char *rev,uint32_t stage,const char *key,const void *bytes,unsigned size)
{
    void *copy=NULL;uint32_t count=0;
    assert(v2h_gxp_cache_load(rev,stage,key,&copy,&count));
    assert(count==size && !memcmp(copy,bytes,size));free(copy);
}
static void miss(const char *rev,uint32_t stage,const char *key)
{
    void *copy=(void *)1;uint32_t count=99;
    assert(!v2h_gxp_cache_load(rev,stage,key,&copy,&count));assert(!copy && !count);
}
static void flag(bool enabled)
{
    if(enabled){FILE *f=fopen(bypass,"wb");assert(f && !fclose(f));}
    else assert(!unlink(bypass));
}
static void *producer(void *arg)
{
    unsigned char b[64];binary(b,sizeof(b),(unsigned)(uintptr_t)arg);
    for(unsigned i=0;i<100;++i) {
        char key[32];snprintf(key,sizeof(key),"producer-%u-%u",(unsigned)(uintptr_t)arg,i);
        v2h_gxp_cache_store("r",0,key,b,sizeof(b));
    }
    return NULL;
}
typedef struct {const unsigned char *a,*b;} Race;
static void *reader(void *arg)
{
    const Race *race=arg;unsigned hits=0;
    for(unsigned i=0;i<500;++i) {
        void *data=NULL;uint32_t size=0;
        if(v2h_gxp_cache_load("r",0,"race",&data,&size)) {
            assert(size==64 && (!memcmp(data,race->a,64) || !memcmp(data,race->b,64)));
            ++hits;free(data);
        } else assert(!data && !size);
    }
    return (void *)(uintptr_t)hits;
}
static void cleanup_directory(const char *directory)
{
    DIR *dir=opendir(directory);assert(dir);struct dirent *entry;
    while((entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,".."))continue;
        char path[1024];assert(snprintf(path,sizeof(path),"%s/%s",directory,entry->d_name)>0);
        assert(!unlink(path));
    }
    assert(!closedir(dir) && !rmdir(directory));
}
static void cleanup(void){cleanup_directory(directory);}
static void expect_uam(const char *dir,const void *bytes,uint32_t capacity)
{
    void *copy=(void *)1;uint32_t count=99;
    bool okay=v2h_uam_cache_load(dir,"r",0,"shared",capacity,&copy,&count);
    if(!bytes){assert(!okay && !copy && !count);return;}
    assert(okay && count==64 && !memcmp(copy,bytes,64));
    /* A hit owns a copy; modifying it must not corrupt the queued record. */
    memset(copy,0,64);free(copy);
}
static void uam_test(const unsigned char *a,const unsigned char *b)
{
    char first[]="/tmp/v2h-uam-first-XXXXXX",second[]="/tmp/v2h-uam-second-XXXXXX";
    assert(mkdtemp(first) && mkdtemp(second));
    uam_cache_store(first,"r",0,"shared",a,64); /* Older disk value. */
    assert(!v2h_gxp_cache_start());hold();
    v2h_gxp_cache_store("r",0,"shared",a,64);entered();
    char dir_copy[512],revision[]="r",source[]="shared";unsigned char caller[64];
    strcpy(dir_copy,first);memcpy(caller,b,64);
    v2h_uam_cache_store(dir_copy,revision,0,source,caller,64);
    memset(dir_copy,'x',strlen(dir_copy));revision[0]='x';memset(source,'x',strlen(source));memset(caller,0xcc,64);
    v2h_uam_cache_store(second,"r",0,"shared",a,64);
    v2h_gxp_cache_store("r",0,"other",b,64);
    assert(snapshot().jobs==4);
    v2h_uam_cache_store(first,"r",0,"shared",b,64);assert(snapshot().deduplicated==1);
    expect("r",0,"shared",a,64);expect_uam(first,b,64);expect_uam(second,a,64);
    expect_uam(first,b,64);expect_uam(first,NULL,63);expect_uam(first,NULL,0);
    fail_alloc=true;expect_uam(first,NULL,64);fail_alloc=false;
    v2h_uam_cache_store(first,"r",0,"dropped",a,64);assert(snapshot().discarded==1);
    release();idle();assert(snapshot().completed==4);
    expect_uam(first,b,64);expect_uam(second,a,64);expect_uam(first,NULL,63);
    void *copy=(void *)1;uint32_t count=99;
    assert(!uam_cache_load(first,"r",0,"dropped",64,&copy,&count) && !copy && !count);
    assert(!v2h_gxp_cache_finish());
    v2h_uam_cache_store(first,"r",0,"after-finish",a,64);assert(snapshot().discarded==2);
    expect_uam(first,b,64);cleanup_directory(first);cleanup_directory(second);cleanup();
    puts("Shared shader cache: UAM/GXP isolation, owned copies, newest pending reads, capacity, OOM, quota and durable cross-load PASS");
}
static void wait_again(unsigned previous,uint64_t expected)
{
    for(unsigned i=0;i<2000;++i) {
        if(__atomic_load_n(&wait_serial,__ATOMIC_SEQ_CST)>previous &&
           __atomic_load_n(&observed_wait_ns,__ATOMIC_SEQ_CST)==expected) {
            /* Taking this lock also proves the worker released it into wait. */
            assert(!snapshot().active);return;
        }
        pause_tick();
    }
    assert(!"worker did not enter the expected quiet/foreground wait");
}
static unsigned advance(uint64_t ns)
{
    mutexLock(&queue_lock);unsigned serial=__atomic_load_n(&wait_serial,__ATOMIC_SEQ_CST);
    __atomic_store_n(&fake_tick,ns,__ATOMIC_SEQ_CST);condvarWakeAll(&changed);
    mutexUnlock(&queue_lock);return serial;
}
static void *blocked_reader(void *data)
{expect("r",0,"disk-seed",data,64);return NULL;}
static void quiet_test(const unsigned char *data)
{
    fake_time=true;assert(!v2h_gxp_cache_start());
    v2h_gxp_cache_store("r",0,"quiet",data,64);
    wait_again(0,250000000);
    unsigned serial=advance(100000000);wait_again(serial,150000000);
    expect("r",0,"quiet",data,64); /* A foreground hit restarts the quiet period. */
    serial=advance(200000000);wait_again(serial,150000000);
    assert(snapshot().jobs==1 && snapshot().completed==0);
    assert(!pthread_mutex_lock(&read_gate));block_read=true;
    assert(!pthread_mutex_unlock(&read_gate));pthread_t reader_thread;
    assert(!pthread_create(&reader_thread,NULL,blocked_reader,(void *)data));
    assert(!pthread_mutex_lock(&read_gate));
    while(!read_entered)assert(!pthread_cond_wait(&read_changed,&read_gate));
    assert(!pthread_mutex_unlock(&read_gate));
    /* Even after quiet expires, an actual disk API call prevents new writes. */
    serial=advance(1000000000);wait_again(serial,1000000000);
    assert(snapshot().jobs==1 && snapshot().completed==0);
    assert(!pthread_mutex_lock(&read_gate));block_read=false;
    assert(!pthread_cond_broadcast(&read_changed));assert(!pthread_mutex_unlock(&read_gate));
    assert(!pthread_join(reader_thread,NULL));
    serial=advance(1100000000);wait_again(serial,150000000);
    /* A translation scope can nest other scopes and cache API calls. A long
     * GLSL/UAM phase must not look idle after the inner cache read returns. */
    v2h_gxp_cache_foreground_begin();v2h_gxp_cache_foreground_begin();
    expect("r",0,"quiet",data,64);
    serial=advance(1200000000);wait_again(serial,800000000);
    serial=__atomic_load_n(&wait_serial,__ATOMIC_SEQ_CST);
    v2h_gxp_cache_foreground_end();wait_again(serial,800000000);
    assert(snapshot().jobs==1 && snapshot().completed==0);
    serial=advance(1300000000);wait_again(serial,700000000);
    serial=__atomic_load_n(&wait_serial,__ATOMIC_SEQ_CST);
    v2h_gxp_cache_foreground_end();wait_again(serial,250000000);
    serial=advance(1400000000);wait_again(serial,150000000);
    advance(1550000000);idle();assert(snapshot().completed==1);
    assert(!v2h_gxp_cache_finish());cleanup();
    puts("Async cache: quiet reset, foreground read, nested scopes and normal quiet drain PASS");
}
static void forced_test(const unsigned char *a,const unsigned char *b)
{
    fake_time=true;__atomic_store_n(&fake_tick,0,__ATOMIC_SEQ_CST);
    assert(!v2h_gxp_cache_start());
    v2h_gxp_cache_foreground_begin();
    v2h_gxp_cache_store("r",0,"forced-first",a,64);
    v2h_gxp_cache_store("r",0,"forced-second",b,64);
    assert(snapshot().jobs==2 && snapshot().foreground_calls==1);
    unsigned serial=advance(1999999999);wait_again(serial,1);
    assert(!snapshot().active && snapshot().completed==0);
    hold();serial=advance(2000000000);entered();
    assert(snapshot().active && snapshot().jobs==2 && snapshot().completed==0);
    advance(3000000000);release();
    /* Keep foreground activity open. The old second job must wait until the
     * 250 ms cooldown after the first forced write completes, not burst. */
    for(unsigned i=0;i<2000 && snapshot().active;++i)pause_tick();
    assert(!snapshot().active && snapshot().completed==1 && snapshot().jobs==1);
    assert(snapshot().forced_attempts==1 && snapshot().backend_write_ns==1000000000 &&
           snapshot().backend_write_max_ns==1000000000);
    serial=__atomic_load_n(&wait_serial,__ATOMIC_SEQ_CST);serial=advance(3249999999);wait_again(serial,1);
    assert(!snapshot().active && snapshot().completed==1);
    hold();serial=advance(3250000000);entered();
    assert(snapshot().active && snapshot().completed==1);
    release();
    for(unsigned i=0;i<2000 && snapshot().active;++i)pause_tick();
    assert(!snapshot().active && snapshot().completed==2 && !snapshot().jobs && snapshot().forced_attempts==2);
    v2h_gxp_cache_foreground_end();assert(!v2h_gxp_cache_finish());cleanup();
    puts("Async cache: aged forced write under foreground load and 250 ms post-completion cooldown PASS");
}
static void forced_shutdown_test(const unsigned char *a,const unsigned char *b)
{
    fake_time=true;__atomic_store_n(&fake_tick,0,__ATOMIC_SEQ_CST);
    assert(!v2h_gxp_cache_start());v2h_gxp_cache_foreground_begin();hold();
    v2h_gxp_cache_store("r",0,"forced-active",a,64);
    v2h_gxp_cache_store("r",0,"forced-cancelled",b,64);
    advance(2000000000);entered();
    assert(snapshot().active && snapshot().jobs==2);
    advance(3000000000);force_timeout=true;
    assert(v2h_gxp_cache_finish()<0);
    V2hGxpCacheStats s=snapshot();
    assert(s.active && !s.accepting && s.jobs==1 && s.discarded==1 && !s.completed);
    release();force_timeout=false;assert(!v2h_gxp_cache_finish());
    s=snapshot();assert(!s.active && !s.jobs && s.completed==1 && s.discarded==1);
    expect("r",0,"forced-active",a,64);miss("r",0,"forced-cancelled");
    v2h_gxp_cache_foreground_end();cleanup();
    puts("Async cache: shutdown discards aged queued job and retains active write ownership PASS");
}
static void affinity_test(const char *mode,const unsigned char *data)
{
    bool expect_set=true;int32_t expected_preferred=0;uint64_t expected_mask=0,allowed_mask=0;Result expected_result=0;
    if(!strcmp(mode,"affinity-7")){expected_preferred=2;expected_mask=allowed_mask=7;}
    else if(!strcmp(mode,"affinity-15")){expected_preferred=2;expected_mask=7;allowed_mask=15;}
    else if(!strcmp(mode,"affinity-5")){expected_preferred=2;expected_mask=allowed_mask=5;}
    else if(!strcmp(mode,"affinity-2")){expected_preferred=1;expected_mask=allowed_mask=2;}
    else if(!strcmp(mode,"affinity-1")){expected_preferred=0;expected_mask=allowed_mask=1;}
    else if(!strcmp(mode,"affinity-empty")){expect_set=false;allowed_mask=8;}
    else if(!strcmp(mode,"affinity-query-fail")){expect_set=false;test_info_result=1;expected_result=1;}
    else if(!strcmp(mode,"affinity-set-fail")){expected_preferred=2;expected_mask=allowed_mask=7;test_set_result=2;expected_result=2;}
    else assert(!"unknown affinity test mode");
    test_allowed_mask=allowed_mask;
    assert(!v2h_gxp_cache_start() && start_calls==1 && info_calls==1);
    assert(set_calls==(unsigned)expect_set && snapshot().writer_cpu.set_result==expected_result);
    if(expect_set)assert(set_handle==0x4567 && set_preferred==expected_preferred && set_mask==expected_mask);
    v2h_gxp_cache_store("r",0,"affinity-work",data,64);idle();
    assert(snapshot().completed==1 && snapshot().accepting);
    expect("r",0,"affinity-work",data,64);
    assert(!v2h_gxp_cache_finish());cleanup();
    puts("Async cache: optional writer affinity policy and default-thread fallback PASS");
}
int main(int argc,char **argv)
{
    alarm(20);
    assert(saturating_add(UINT64_MAX-2,3)==UINT64_MAX && saturating_add(5,7)==12);
    V2hGxpCacheStats observed,unchanged;memset(&observed,0xa5,sizeof(observed));unchanged=observed;
    mutexLock(&queue_lock);
    assert(!v2h_gxp_cache_try_stats(&observed) && !memcmp(&observed,&unchanged,sizeof(observed)));
    mutexUnlock(&queue_lock);
    v2h_gxp_cache_foreground_begin();v2h_gxp_cache_foreground_begin();
    assert(v2h_gxp_cache_try_stats(&observed) && observed.foreground_calls==2);
    v2h_gxp_cache_foreground_end();v2h_gxp_cache_foreground_end();
    char temp[]="/tmp/v2h-async-XXXXXX";assert(mkdtemp(temp));strcpy(directory,temp);
    assert(snprintf(bypass,sizeof(bypass),"%s/bypass",directory)>0);
    unsigned char a[64],b[64];binary(a,64,17);binary(b,64,29);
    gxm_compiled_cache_store("r",0,"disk-seed",a,64);
    gxm_compiled_cache_store("r",0,"race",a,64);
    if(argc>1 && !strcmp(argv[1],"uam")){uam_test(a,b);return 0;}
    if(argc>1 && !strcmp(argv[1],"quiet")){quiet_test(a);return 0;}
    if(argc>1 && !strcmp(argv[1],"forced")){forced_test(a,b);return 0;}
    if(argc>1 && !strcmp(argv[1],"forced-stop")){forced_shutdown_test(a,b);return 0;}
    if(argc>1 && !strncmp(argv[1],"affinity-",9)){affinity_test(argv[1],a);return 0;}
    if(argc>1) {
        fail_create=!strcmp(argv[1],"create-fail");fail_start=!strcmp(argv[1],"start-fail");
        fail_close=!strcmp(argv[1],"close-fail");fail_wait=!strcmp(argv[1],"wait-fail");
        if(!strcmp(argv[1],"cold-finish")){assert(!v2h_gxp_cache_finish());assert(v2h_gxp_cache_start()<0);}
        else if(fail_create || fail_start) {
            assert(v2h_gxp_cache_start()<0);v2h_gxp_cache_store("r",0,"disabled",b,64);
            assert(snapshot().start_result==1);
            assert(!snapshot().jobs && snapshot().discarded==1);miss("r",0,"disabled");
        } else if(fail_close) {
            assert(!v2h_gxp_cache_start());assert(v2h_gxp_cache_finish()<0);
            fail_close=false;assert(!v2h_gxp_cache_finish());
        } else {
            assert(fail_wait && !v2h_gxp_cache_start());
            for(unsigned i=0;i<2000 && snapshot().accepting;++i)pause_tick();
            assert(!snapshot().accepting);
        }
        expect("r",0,"disk-seed",a,64);assert(!v2h_gxp_cache_finish());cleanup();
        puts("Async cache lifecycle failure/fallback PASS");return 0;
    }
    assert(!v2h_gxp_cache_start() && !v2h_gxp_cache_start());
    hold();char rev[]="revision-A",key[]="owned-first";unsigned char caller[64];memcpy(caller,a,64);
    v2h_gxp_cache_store(rev,0,key,caller,64);entered();
    memset(rev,'x',sizeof(rev)-1);memset(key,'x',sizeof(key)-1);memset(caller,0xcc,64);
    expect("revision-A",0,"owned-first",a,64);
    expect("r",0,"disk-seed",a,64); /* Writer mutex is held: must not block. */
    miss("revision-B",0,"owned-first");miss("revision-A",4,"owned-first");
    fail_alloc=true;miss("revision-A",0,"owned-first");
    v2h_gxp_cache_store("r",0,"oom",a,64);fail_alloc=false;
    assert(snapshot().jobs==1 && snapshot().discarded==1);
    v2h_gxp_cache_store("revision-A",0,"owned-first",b,64);
    expect("revision-A",0,"owned-first",b,64); /* Newest immutable pending value. */
    v2h_gxp_cache_store("revision-A",0,"owned-first",b,64);assert(snapshot().deduplicated==1);
    flag(true);miss("revision-A",0,"owned-first");v2h_gxp_cache_store("r",0,"bypass",a,64);flag(false);
    assert(snapshot().jobs==2);
    unsigned char large[4096];binary(large,sizeof(large),9);v2h_gxp_cache_store("r",0,"too-big",large,sizeof(large));
    assert(snapshot().jobs==2 && snapshot().discarded==2);
    v2h_gxp_cache_store("revision-A",0,"owned-first",a,64);
    expect("revision-A",0,"owned-first",a,64); /* A -> B -> A must not deduplicate the old in-flight A. */
    assert(snapshot().jobs==3);
    v2h_gxp_cache_store("revision-A",0,"owned-first",a,64);assert(snapshot().deduplicated==2);
    pthread_t producers[4];for(unsigned i=0;i<4;++i)assert(!pthread_create(&producers[i],NULL,producer,(void *)(uintptr_t)i));
    for(unsigned i=0;i<4;++i)assert(!pthread_join(producers[i],NULL));
    assert(snapshot().jobs==4 && snapshot().peak_bytes<=GXM_ASYNC_MAX_BYTES);
    release();idle();expect("revision-A",0,"owned-first",a,64);
    assert(!snapshot().bytes && snapshot().completed==4);
    void *cross=NULL;uint32_t cross_size=0;
    assert(gxm_compiled_cache_load("revision-A",0,"owned-first",&cross,&cross_size));
    assert(cross_size==64 && !memcmp(cross,a,64));free(cross);
    v2h_gxp_cache_store("r",0,"corrupt-me",a,64);idle();
    char path[768];size_t length;unsigned char rhash[20],shash[20];
    assert(cache_key(directory,"r",0,"corrupt-me",path,&length,rhash,shash));
    FILE *corrupt=fopen(path,"r+b");assert(corrupt && !fseek(corrupt,-1,SEEK_END));
    int last=fgetc(corrupt);assert(last!=EOF && !fseek(corrupt,-1,SEEK_END));
    assert(fputc(last^128,corrupt)!=EOF && !fclose(corrupt));
    miss("r",0,"corrupt-me");
    v2h_gxp_cache_store("r",0,"corrupt-me",b,64);idle();expect("r",0,"corrupt-me",b,64);
    Race race={a,b};pthread_t readers[4];
    for(unsigned i=0;i<4;++i)assert(!pthread_create(&readers[i],NULL,reader,&race));
    for(unsigned i=0;i<200;++i)v2h_gxp_cache_store("r",0,"race",(i&1)?a:b,64);
    for(unsigned i=0;i<4;++i){void *hits;assert(!pthread_join(readers[i],&hits));assert((uintptr_t)hits>0);}
    idle();
    hold();v2h_gxp_cache_store("r",0,"worker-bypass",a,64);entered();flag(true);release();idle();flag(false);
    miss("r",0,"worker-bypass"); /* Original writer rechecks the bypass flag. */
    hold();v2h_gxp_cache_store("r",0,"active-at-close",a,64);entered();
    v2h_gxp_cache_store("r",0,"cancelled",b,64);force_timeout=true;
    assert(v2h_gxp_cache_finish()<0 && snapshot().jobs==1 && snapshot().active && !snapshot().accepting);
    expect("r",0,"active-at-close",a,64); /* Ownership retained on timeout. */
    release();force_timeout=false;assert(!v2h_gxp_cache_finish());
    assert(!snapshot().jobs && !snapshot().bytes && !snapshot().active && closes==1);
    assert(!v2h_gxp_cache_finish() && v2h_gxp_cache_start()<0);
    miss("r",0,"cancelled");expect("r",0,"active-at-close",a,64);
    cleanup();puts("Async cache: immutable ownership, pending/disk reads, bounds, concurrent producers, bypass, OOM, cancellation and retained shutdown PASS");
}
