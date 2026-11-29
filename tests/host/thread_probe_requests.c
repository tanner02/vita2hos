#define _GNU_SOURCE
#include <stdint.h>
#include <stdbool.h>
static char request_flag_path[512],request_path[512],status_path[512],status_temp_path[512],report_path[512];
static uint64_t request_lifetime_ns=UINT64_C(600000000000),sample_interval_ns=1;
#define THREAD_PROBE_REQUEST_FLAG request_flag_path
#define THREAD_PROBE_REQUEST_PATH request_path
#define THREAD_PROBE_STATUS_PATH status_path
#define THREAD_PROBE_STATUS_TEMP_PATH status_temp_path
#define THREAD_PROBE_REPORT_PATH report_path
#define THREAD_PROBE_SAMPLE_INTERVAL_NS sample_interval_ns
#define THREAD_PROBE_REQUEST_LIFETIME_NS request_lifetime_ns
#define THREAD_PROBE_REQUEST_POLL_NS 1000000
/* Reuse the existing pthread-backed native worker doubles and legacy checks. */
#define main legacy_thread_probe_main
#include "thread_probe.c"
#undef main
#include "thread_probe_request.h"

static void little_write(unsigned char *bytes,uint64_t value,unsigned size)
{for(unsigned i=0;i<size;++i)bytes[i]=(unsigned char)(value>>(i*8));}
static void packet(unsigned char *bytes,uint64_t epoch,uint64_t sequence,uint32_t uid)
{
    memset(bytes,0,32);memcpy(bytes,"V2HTHR1\n",8);
    little_write(bytes+8,epoch,8);little_write(bytes+16,sequence,8);little_write(bytes+24,uid,4);
}
static void rejected(const void *bytes,size_t size,uint64_t epoch,uint64_t previous)
{
    ThreadProbeRequest out={UINT64_C(0xdeadbeef),123},saved=out;
    assert(!thread_probe_request_decode(bytes,size,epoch,previous,&out));assert(!memcmp(&out,&saved,sizeof(out)));
}
static void codec(void)
{
    unsigned char storage[66]={0},*bytes=storage+1;uint64_t epoch=UINT64_C(0x123456789abcdef0);
    packet(bytes,epoch,UINT64_C(0x1020304050607080),0x12345678);ThreadProbeRequest out;
    assert(thread_probe_request_decode(bytes,32,epoch,1,&out));
    assert(out.sequence==UINT64_C(0x1020304050607080) && out.uid==0x12345678);
    for(size_t size=0;size<=64;++size)if(size!=32)rejected(bytes,size,epoch,0);
    rejected(NULL,32,epoch,0);assert(!thread_probe_request_decode(bytes,32,epoch,0,NULL));
    rejected(bytes,32,0,0);rejected(bytes,32,epoch+1,0);rejected(bytes,32,epoch,out.sequence);
    rejected(bytes,32,epoch,UINT64_MAX);
    for(unsigned i=0;i<8;++i){bytes[i]^=1;rejected(bytes,32,epoch,0);bytes[i]^=1;}
    for(unsigned i=28;i<32;++i){bytes[i]=1;rejected(bytes,32,epoch,0);bytes[i]=0;}
    packet(bytes,epoch,0,1);rejected(bytes,32,epoch,0);
    packet(bytes,epoch,1,0);rejected(bytes,32,epoch,0);
    packet(bytes,epoch,1,UINT32_C(0x80000000));rejected(bytes,32,epoch,0);
    packet(bytes,epoch,UINT64_MAX,INT32_MAX);
    assert(thread_probe_request_decode(bytes,32,epoch,UINT64_MAX-1,&out));assert(out.uid==INT32_MAX);
}
static void write_request(uint64_t epoch,uint64_t sequence,uint32_t uid,int corrupt)
{
    unsigned char bytes[33]={0};packet(bytes,epoch,sequence,uid);
    if(corrupt==1)bytes[28]=1;
    FILE *file=fopen(request_path,"wb");assert(file);
    size_t size=corrupt==2?33:32;assert(fwrite(bytes,1,size,file)==size && !fclose(file));
}
static void await_status(const char *phase,uint64_t sequence)
{
    uint64_t start=armGetSystemTick();char want[100],want_phase[100],text[512];
    snprintf(want,sizeof(want),"\"sequence\":\"%016" PRIx64 "\"",sequence);
    snprintf(want_phase,sizeof(want_phase),"\"phase\":\"%s\"",phase);
    for(;;) {
        FILE *file=fopen(status_path,"rb");size_t size=0;
        if(file){size=fread(text,1,sizeof(text)-1,file);assert(!fclose(file));}text[size]=0;
        bool phase_matches=strstr(text,want_phase)!=NULL ||
            (!strcmp(phase,"completed") && strstr(text,"\"phase\":\"limit\"")!=NULL);
        if(phase_matches && strstr(text,want))return;
        assert(armGetSystemTick()-start<3000000000);usleep(1000);
    }
}
static unsigned report_rows(void)
{
    FILE *file=fopen(report_path,"rb");assert(file);char line[512];unsigned rows=0;
    assert(fgets(line,sizeof(line),file) && strstr(line,"thread-probe-v2 epoch="));
    while(fgets(line,sizeof(line),file)){assert(strstr(line,"THREAD_CONTEXT_SAMPLE epoch="));++rows;}
    assert(!ferror(file) && !fclose(file));return rows;
}
int main(void)
{
    assert(!legacy_thread_probe_main());codec();
    char dir[]="/tmp/codex-thread-requests-XXXXXX";assert(mkdtemp(dir));
#define PATH(variable,name) assert(snprintf(variable,sizeof(variable),"%s/" name,dir)>0)
    PATH(flag_path,"enabled");PATH(request_flag_path,"requests-enabled");PATH(request_path,"request");
    PATH(status_path,"status");PATH(status_temp_path,"status-tmp");PATH(report_path,"report");
#undef PATH
    FILE *file=fopen(flag_path,"wb");assert(file && !fclose(file));
    file=fopen(request_flag_path,"wb");assert(file && !fclose(file));
    unsigned baseline=atomic_load(&samples),media=atomic_load(&records);
    assert(thread_probe_start(capture,fatal)==1);await_status("ready",0);uint64_t first_epoch=request_epoch;
    /* Explicit requests work without an automatic media focus. */
    write_request(first_epoch,1,123,0);await_status("completed",1);
    assert(atomic_load(&samples)==baseline+3 && atomic_load(&last_uid)==123 && report_rows()==3);
    usleep(120000);assert(atomic_load(&samples)==baseline+3); /* Duplicate file ignored. */
    write_request(first_epoch+1,2,456,0);usleep(120000);assert(atomic_load(&samples)==baseline+3);
    write_request(first_epoch,2,456,1);usleep(120000);assert(atomic_load(&samples)==baseline+3);
    write_request(first_epoch,2,456,2);usleep(120000);assert(atomic_load(&samples)==baseline+3);
    write_request(first_epoch,2,0,0);usleep(120000);assert(atomic_load(&samples)==baseline+3);
    for(unsigned sequence=2;sequence<=8;++sequence) {
        write_request(first_epoch,sequence,sequence+200,0);await_status("completed",sequence);
    }
    await_status("limit",8);assert(atomic_load(&samples)==baseline+24 && report_rows()==24);
    write_request(first_epoch,9,999,0);usleep(120000);assert(atomic_load(&samples)==baseline+24);
    assert(!thread_probe_finish());assert(atomic_load(&records)==media);
    assert(thread_probe_start(capture,fatal)==1);await_status("ready",0);assert(request_epoch!=first_epoch);
    usleep(120000);assert(atomic_load(&samples)==baseline+24 && report_rows()==0);
    write_request(request_epoch,1,456,0);await_status("completed",1);
    assert(atomic_load(&last_uid)==456 && report_rows()==3);assert(!thread_probe_finish());await_status("stopped",1);
    /* Cancellation interrupts the interval between samples, then joins. */
    sample_interval_ns=UINT64_C(500000000);unsigned partial_before=atomic_load(&samples);
    assert(thread_probe_start(capture,fatal)==1);await_status("ready",0);
    write_request(request_epoch,1,457,0);await_count(&samples,partial_before+1);
    assert(!thread_probe_finish());await_status("stopped",1);
    assert(report_rows()==1);sample_interval_ns=1;
    /* The request listener also ends without any requests after its deadline. */
    request_lifetime_ns=1000000;
    assert(thread_probe_start(capture,fatal)==1);await_status("stopped",0);
    assert(!thread_probe_finish() && report_rows()==0);request_lifetime_ns=UINT64_C(600000000000);
    unsigned prior_fatals=atomic_load(&fatals);fatal_sample=true;
    assert(thread_probe_start(capture,fatal)==1);await_status("ready",0);
    write_request(request_epoch,1,789,0);await_count(&fatals,prior_fatals+1);assert(!thread_probe_finish());
    assert(report_rows()==0);fatal_sample=false;
    /* A report failure ends sampling after resume; it cannot trigger retries. */
    assert(thread_probe_start(capture,fatal)==1);await_status("ready",0);
    assert(!unlink(report_path) && !mkdir(report_path,0700));
    unsigned before=atomic_load(&samples);write_request(request_epoch,1,321,0);await_status("report_error",1);
    usleep(120000);assert(atomic_load(&samples)==before+1);assert(!thread_probe_finish());
    assert(!rmdir(report_path));
    assert(!unlink(flag_path) && !unlink(request_flag_path) && !unlink(request_path) && !unlink(status_path));
    assert(!rmdir(dir) && creates==closes);
    puts("On-demand thread requests: byte protocol, stale/duplicate rejection, limits, late retargeting, fatal and report-error paths passed.");
}
