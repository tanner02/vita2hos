#ifndef VITA2HOS_CACHE_STORE_TIMING_H
#define VITA2HOS_CACHE_STORE_TIMING_H

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define V2H_CACHE_STORE_TIMING_PHASES 13U
#define V2H_CACHE_STORE_TIMING_LIMIT 32U

typedef struct {
    uint64_t phase_ns[V2H_CACHE_STORE_TIMING_PHASES];
    uint64_t phase_start_ns;
    uint32_t sequence,scan_read_count,scan_stat_count,rename_eexist_count;
    uint32_t current_phase;
    bool active,has_phase;
} V2hCacheStoreTiming;

static V2hCacheStoreTiming v2h_cache_store_timing;

static uint64_t v2h_cache_store_timing_add(uint64_t a,uint64_t b)
{ return UINT64_MAX-a<b?UINT64_MAX:a+b; }

static void v2h_cache_store_timing_begin(void)
{
    V2hCacheStoreTiming *t=&v2h_cache_store_timing;
    if(t->sequence>=V2H_CACHE_STORE_TIMING_LIMIT){t->active=false;return;}
    memset(t->phase_ns,0,sizeof(t->phase_ns));
    t->scan_read_count=0;t->scan_stat_count=0;t->rename_eexist_count=0;
    t->current_phase=0;t->has_phase=false;t->active=true;++t->sequence;
    t->phase_start_ns=V2H_CACHE_STORE_TIMING_NOW_NS();
}

static void v2h_cache_store_timing_phase(uint32_t phase)
{
    V2hCacheStoreTiming *t=&v2h_cache_store_timing;
    if(!t->active)return;
    uint64_t now=V2H_CACHE_STORE_TIMING_NOW_NS();
    if(t->has_phase && t->current_phase<V2H_CACHE_STORE_TIMING_PHASES)
        t->phase_ns[t->current_phase]=v2h_cache_store_timing_add(
            t->phase_ns[t->current_phase],now-t->phase_start_ns);
    t->current_phase=phase;t->phase_start_ns=now;t->has_phase=true;
    if(phase==4U && t->scan_read_count!=UINT32_MAX)++t->scan_read_count;
    if(phase==5U && t->scan_stat_count!=UINT32_MAX)++t->scan_stat_count;
}

static void v2h_cache_store_timing_note_rename_eexist(void)
{
    V2hCacheStoreTiming *t=&v2h_cache_store_timing;
    if(t->active && t->rename_eexist_count!=UINT32_MAX)++t->rename_eexist_count;
}

static void v2h_cache_store_timing_emit_record(uint32_t error)
{
    V2hCacheStoreTiming *t=&v2h_cache_store_timing;
    char record[512];
    int n=snprintf(record,sizeof(record),
        "CACHE_STORE_TIMING store=%s seq=%" PRIu32 " final=%" PRIu32 " error=%" PRIu32
        " read=%" PRIu32 " stat=%" PRIu32 " eexist=%" PRIu32 " phase_ns=",
        V2H_CACHE_STORE_TIMING_STORE,t->sequence,t->current_phase,error,
        t->scan_read_count,t->scan_stat_count,t->rename_eexist_count);
    bool okay=n>0 && (size_t)n<sizeof(record);
    size_t used=okay?(size_t)n:0;
    for(uint32_t i=0;okay && i<V2H_CACHE_STORE_TIMING_PHASES;i++) {
        n=snprintf(record+used,sizeof(record)-used,"%s%" PRIu64,i?",":"",t->phase_ns[i]);
        okay=n>0 && (size_t)n<sizeof(record)-used;
        if(okay)used+=(size_t)n;
    }
    if(okay && used+1<sizeof(record)) {
        record[used++]='\n';
        V2H_CACHE_STORE_TIMING_EMIT(record,used);
    }
}

static void v2h_cache_store_timing_finish(uint32_t error)
{
    V2hCacheStoreTiming *t=&v2h_cache_store_timing;
    if(!t->active)return;
    uint64_t now=V2H_CACHE_STORE_TIMING_NOW_NS();
    if(t->has_phase && t->current_phase<V2H_CACHE_STORE_TIMING_PHASES)
        t->phase_ns[t->current_phase]=v2h_cache_store_timing_add(
            t->phase_ns[t->current_phase],now-t->phase_start_ns);
    t->active=false;
    v2h_cache_store_timing_emit_record(error);
}

#endif
