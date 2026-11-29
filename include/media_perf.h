#ifndef VITA2HOS_MEDIA_PERF_H
#define VITA2HOS_MEDIA_PERF_H
#include <switch.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include "media_probe.h"
#include "log.h"
typedef struct {atomic_uint calls,records;} MediaPerfBudget;
static inline uint64_t media_perf_begin(void)
{return media_probe_active()?armGetSystemTick():0;}
static inline uint64_t media_perf_tick(uint64_t start)
{return start?armGetSystemTick():0;}
static inline uint64_t media_perf_us(uint64_t begin,uint64_t end)
{return begin?armTicksToNs(end-begin)/1000:0;}
/* Four initial calls, slow calls, periodic samples or explicit progress,
 * with a hard 16-record budget shared by concurrent callers. */
static inline bool media_perf_claim(MediaPerfBudget *budget,uint64_t begin,uint64_t end,bool force,unsigned *call)
{
    if(!begin)return false;
    *call=atomic_fetch_add_explicit(&budget->calls,1,memory_order_relaxed)+1;
    if(!force && *call>4 && *call%128 && media_perf_us(begin,end)<10000)return false;
    unsigned records=atomic_load_explicit(&budget->records,memory_order_relaxed);
    while(records<16)if(atomic_compare_exchange_weak_explicit(&budget->records,&records,records+1,memory_order_relaxed,memory_order_relaxed))return true;
    return false;
}
static inline void media_perf_record(const char *format,...) __attribute__((format(printf,1,2)));
static inline void media_perf_record(const char *format,...)
{
    char line[512];va_list args;va_start(args,format);int n=vsnprintf(line,sizeof(line),format,args);va_end(args);
    if(n>0 && (unsigned)n<sizeof(line)){media_probe_record("%s",line);LOG("%s",line);}
}
#endif
