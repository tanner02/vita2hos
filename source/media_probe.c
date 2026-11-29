#include <stdarg.h>
#include <stdio.h>
#include <limits.h>
#include <stdatomic.h>
#include <switch.h>
#include "config.h"
#include "media_probe.h"
#ifndef MEDIA_PROBE_FLAG
#define MEDIA_PROBE_FLAG VITA2HOS_ROOT_PATH "/media-probe.enabled"
#endif
#ifndef MEDIA_PROBE_REPORT
#define MEDIA_PROBE_REPORT VITA2HOS_ROOT_PATH "/media-probe.txt"
#endif
#define MEDIA_PROBE_LIMIT 256U
static Mutex media_probe_lock;
static bool checked,enabled;
static unsigned records;
static atomic_uint focus_generation=1;
static _Thread_local unsigned focused_generation,focused_events,focused_delays;
static _Atomic(void (*)(void)) focus_callback;
void media_probe_set_focus_callback(void (*callback)(void))
{atomic_store_explicit(&focus_callback,callback,memory_order_release);}
bool media_probe_active(void)
{
    mutexLock(&media_probe_lock);
    if(!checked) {
        FILE *file=fopen(MEDIA_PROBE_FLAG,"rb");
        enabled=file!=NULL;if(file)fclose(file);
        checked=true;
    }
    bool result=enabled;
    mutexUnlock(&media_probe_lock);return result;
}
void media_probe_record(const char *format,...)
{
    if(!media_probe_active())return;
    mutexLock(&media_probe_lock);
    if(records<MEDIA_PROBE_LIMIT) {
        ++records;
        char line[512];va_list args;va_start(args,format);
        int length=vsnprintf(line,sizeof(line),format,args);va_end(args);
        if(length>0 && (unsigned)length<sizeof(line)) {
            FILE *file=fopen(MEDIA_PROBE_REPORT,"ab");
            if(file) {
                fwrite(line,1,(size_t)length,file);fwrite("\n",1,1,file);
                fclose(file);
            }
        }
    }
    mutexUnlock(&media_probe_lock);
}
void media_probe_finish(void)
{
    mutexLock(&media_probe_lock);checked=enabled=false;records=0;
    unsigned generation=atomic_load_explicit(&focus_generation,memory_order_relaxed);
    /* Never reuse an epoch, including the practically unreachable wrap. */
    if(generation)atomic_store_explicit(&focus_generation,generation==UINT_MAX?0:generation+1,memory_order_release);
    mutexUnlock(&media_probe_lock);
}
void media_probe_focus_current_thread(void)
{
    if(!media_probe_active())return;
    bool newly_focused=false;unsigned generation=0;void (*callback)(void)=NULL;
    mutexLock(&media_probe_lock);
    if(enabled) {
        generation=atomic_load_explicit(&focus_generation,memory_order_acquire);
        if(generation && focused_generation!=generation) {
            focused_generation=generation;focused_events=focused_delays=0;newly_focused=true;
            callback=atomic_load_explicit(&focus_callback,memory_order_acquire);
        }
    }
    mutexUnlock(&media_probe_lock);
    if(newly_focused)media_probe_record("MEDIA_THREAD_FOCUS generation=%u",generation);
    if(callback)callback();
}
bool media_probe_claim_kernel_event(void)
{
    unsigned generation=atomic_load_explicit(&focus_generation,memory_order_acquire);
    if(!generation || focused_generation!=generation || focused_events>=32)return false;
    ++focused_events;return true;
}
bool media_probe_claim_delay_event(void)
{
    unsigned generation=atomic_load_explicit(&focus_generation,memory_order_acquire);
    if(!generation || focused_generation!=generation || focused_delays>=4)return false;
    ++focused_delays;return true;
}
