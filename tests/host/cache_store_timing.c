#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "uam_shader_cache.h"

static uint64_t fake_ns;
static char records[40][512];
static size_t record_sizes[40];
static unsigned record_count;
static bool force_eexist;
static uint64_t test_now_ns(void) { fake_ns+=100;return fake_ns; }
static void capture_record(const char *line,size_t size);
static int test_rename(const char *from,const char *to)
{
    if(force_eexist){force_eexist=false;errno=EEXIST;return -1;}
    return rename(from,to);
}
#define VITA2HOS_CACHE_STORE_TIMING 1
#define V2H_CACHE_STORE_TIMING_NOW_NS() test_now_ns()
#define V2H_CACHE_STORE_TIMING_EMIT(line,size) capture_record((line),(size))
#define rename test_rename
#include "../../source/uam_shader_cache.c"
#undef rename
#undef V2H_CACHE_STORE_TIMING_EMIT
#undef V2H_CACHE_STORE_TIMING_NOW_NS
#undef VITA2HOS_CACHE_STORE_TIMING

static void capture_record(const char *line,size_t size)
{
    assert(!v2h_cache_store_timing.active);
    assert(record_count<sizeof(records)/sizeof(records[0]) && size<sizeof(records[0]));
    memcpy(records[record_count],line,size);records[record_count][size]=0;
    record_sizes[record_count++]=size;
}

static void binary(unsigned char data[32])
{
    memset(data,0,32);memcpy(data,"DKSH",4);
    data[4]=24;data[8]=24;data[12]=8;
}
static void write_owned_dummy(const char *directory,char fill)
{
    char path[768];int n=snprintf(path,sizeof(path),"%s/00000000-%040x.vsc",directory,(unsigned char)fill);
    assert(n>0 && (size_t)n<sizeof(path));FILE *file=fopen(path,"wb");assert(file);
    assert(fputc(fill,file)==(unsigned char)fill && !fclose(file));
}
static unsigned field_u32(const char *line,const char *name)
{
    const char *at=strstr(line,name);assert(at);unsigned value=UINT32_MAX;
    assert(sscanf(at+strlen(name),"%u",&value)==1);return value;
}
static void validate_record(unsigned index,uint32_t sequence,uint32_t final,uint32_t error)
{
    assert(index<record_count && record_sizes[index]<512);
    const char *line=records[index];
    assert(strstr(line,"CACHE_STORE_TIMING store=uam ") && line[record_sizes[index]-1]=='\n');
    assert(field_u32(line,"seq=")==sequence && field_u32(line,"final=")==final && field_u32(line,"error=")==error);
    assert(!strstr(line,"identity")&&!strstr(line,"revision")&&!strstr(line,"/tmp/"));
}
static void clear_directory(const char *path)
{
    DIR *dir=opendir(path);assert(dir);struct dirent *entry;
    while((entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".")||!strcmp(entry->d_name,".."))continue;
        char file[768];int n=snprintf(file,sizeof(file),"%s/%s",path,entry->d_name);
        assert(n>0 && (size_t)n<sizeof(file) && !unlink(file));
    }
    assert(!closedir(dir) && !rmdir(path));
}
int main(void)
{
    char directory[]="/tmp/v2h-store-timing-XXXXXX";assert(mkdtemp(directory));
    write_owned_dummy(directory,'a');write_owned_dummy(directory,'b');
    unsigned char data[32];binary(data);
    uam_cache_store(directory,"revision-private",0,"identity-private",data,sizeof(data));
    validate_record(0,1,UAM_CACHE_STORE_DONE,UAM_CACHE_STORE_ERROR_NONE);
    assert(field_u32(records[0],"read=")>=1 && field_u32(records[0],"stat=")==3);
    const char *phases=strstr(records[0],"phase_ns=");assert(phases);
    uint64_t values[V2H_CACHE_STORE_TIMING_PHASES];
    assert(sscanf(phases+9,"%" SCNu64 ",%" SCNu64 ",%" SCNu64 ",%" SCNu64 ",%" SCNu64,
        &values[0],&values[1],&values[2],&values[3],&values[4])==5);
    assert(values[0]==0 && values[4]==(uint64_t)field_u32(records[0],"read=")*100);

    force_eexist=true;
    uam_cache_store(directory,"revision-private",0,"identity-private",data,sizeof(data));
    validate_record(1,2,UAM_CACHE_STORE_DONE,UAM_CACHE_STORE_ERROR_NONE);
    assert(field_u32(records[1],"eexist=")==1);
    uam_cache_store(directory,"revision-private",0,"invalid",NULL,0);
    validate_record(2,3,UAM_CACHE_STORE_FAILED,UAM_CACHE_STORE_ERROR_INVALID_DATA);

    for(unsigned i=3;i<32;i++) {
        char identity[32];assert(snprintf(identity,sizeof(identity),"identity-%u",i)>0);
        uam_cache_store(directory,"revision-private",0,identity,data,sizeof(data));
    }
    assert(record_count==32 && v2h_cache_store_timing.sequence==32);
    uint64_t capped_clock=fake_ns;
    uam_cache_store(directory,"revision-private",0,"identity-over-cap",data,sizeof(data));
    assert(record_count==32 && !v2h_cache_store_timing.active && fake_ns==capped_clock);

    memset(&v2h_cache_store_timing,0,sizeof(v2h_cache_store_timing));
    v2h_cache_store_timing_begin();
    v2h_cache_store_timing_phase(4);
    v2h_cache_store_timing_phase(4);
    v2h_cache_store_timing_phase(5);
    v2h_cache_store_timing_phase(5);
    v2h_cache_store_timing_finish(0);
    assert(v2h_cache_store_timing.phase_ns[4]==200);
    assert(v2h_cache_store_timing.phase_ns[5]==200);
    assert(v2h_cache_store_timing.scan_read_count==2);
    assert(v2h_cache_store_timing.scan_stat_count==2);

    memset(&v2h_cache_store_timing,0,sizeof(v2h_cache_store_timing));
    v2h_cache_store_timing_begin();
    v2h_cache_store_timing.phase_ns[4]=UINT64_MAX-50;
    v2h_cache_store_timing.scan_read_count=UINT32_MAX-1;
    v2h_cache_store_timing.scan_stat_count=UINT32_MAX-1;
    v2h_cache_store_timing_phase(4);
    v2h_cache_store_timing_phase(5);
    v2h_cache_store_timing_phase(5);
    v2h_cache_store_timing_finish(0);
    assert(v2h_cache_store_timing.phase_ns[4]==UINT64_MAX);
    assert(v2h_cache_store_timing.scan_read_count==UINT32_MAX);
    assert(v2h_cache_store_timing.scan_stat_count==UINT32_MAX);

    V2hCacheStoreTiming *timing=&v2h_cache_store_timing;
    timing->sequence=UINT32_MAX;timing->current_phase=UINT32_MAX;
    timing->scan_read_count=UINT32_MAX;timing->scan_stat_count=UINT32_MAX;
    timing->rename_eexist_count=UINT32_MAX;
    for(unsigned i=0;i<V2H_CACHE_STORE_TIMING_PHASES;i++)timing->phase_ns[i]=UINT64_MAX;
    v2h_cache_store_timing_emit_record(UINT32_MAX);
    assert(record_count==35 && record_sizes[34]<512 && records[34][record_sizes[34]-1]=='\n');
    assert(field_u32(records[34],"seq=")==UINT32_MAX && field_u32(records[34],"eexist=")==UINT32_MAX);
    clear_directory(directory);
    puts("Cache store phase timing: actual store hooks, repeated phases, error, EEXIST, cap and bounded maximum record PASS");
    return 0;
}
