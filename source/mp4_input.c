#include "mp4_input.h"
#include <limits.h>
#include <string.h>
#include <stdlib.h>
#include <stdatomic.h>

#define READ_WINDOW 65536u
#define READ_PAUSED 1u
#define READ_STOPPED 2u
struct Mp4ReadControl {atomic_uint flags,epoch;};
_Static_assert(ATOMIC_INT_LOCK_FREE==2,"MP4 read controls need lock-free native counters");
Mp4ReadControl *mp4_read_control_create(void)
{
    Mp4ReadControl *c=malloc(sizeof(*c));if(c) {atomic_init(&c->flags,0);atomic_init(&c->epoch,0);}return c;
}
void mp4_read_control_destroy(Mp4ReadControl *c) {free(c);}
void mp4_read_control_pause(Mp4ReadControl *c)
{
    if(c) {atomic_fetch_or_explicit(&c->flags,READ_PAUSED,memory_order_release);atomic_fetch_add_explicit(&c->epoch,1,memory_order_release);}
}
void mp4_read_control_resume(Mp4ReadControl *c)
{
    if(c)atomic_fetch_and_explicit(&c->flags,~READ_PAUSED,memory_order_release);
}
void mp4_read_control_stop(Mp4ReadControl *c)
{
    if(c)atomic_fetch_or_explicit(&c->flags,READ_STOPPED,memory_order_release);
}

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(SceAvPlayerFileReplacement)==20,"MP4 file callback ABI");
#endif

static bool exact_read(Mp4Input *input,uint64_t offset,void *data,size_t size)
{
    unsigned char *cursor=data;
    while(size) {
        uint32_t want=size>INT_MAX?INT_MAX:(uint32_t)size;
        int got=input->callbacks.readOffset(input->callbacks.objectPointer,cursor,offset,want);
        if(got<=0 || (uint32_t)got>want)return false;
        cursor+=got;offset+=(uint32_t)got;size-=(uint32_t)got;
    }
    return true;
}
enum {FILL_OK,FILL_FAILED,FILL_PAUSED};
static void invalidate_windows(Mp4Input *input)
{
    for(unsigned i=0;i<MP4_READ_WINDOWS;++i)input->windows[i].size=0;
}
static void promote_window(Mp4Input *input,unsigned index)
{
    Mp4ReadWindow selected=input->windows[index];
    for(unsigned i=index;i>0;--i)input->windows[i]=input->windows[i-1];
    input->windows[0]=selected;
}
static bool find_window(Mp4Input *input,uint64_t offset)
{
    for(unsigned i=0;i<MP4_READ_WINDOWS;++i) {
        Mp4ReadWindow *w=&input->windows[i];
        if(offset>=w->begin && offset-w->begin<w->size) {promote_window(input,i);return true;}
    }
    return false;
}
static int fill_window(Mp4Input *input,uint64_t offset)
{
    unsigned victim=MP4_READ_WINDOWS-1;
    for(unsigned i=0;i<MP4_READ_WINDOWS;++i)if(!input->windows[i].size) {victim=i;break;}
    Mp4ReadWindow *window=&input->windows[victim];
    if(!window->data) {
        window->data=malloc(READ_WINDOW);
        if(!window->data) {
            /* Extra cache capacity must not require more memory to read. */
            for(unsigned i=MP4_READ_WINDOWS;i>0;--i)if(input->windows[i-1].data) {victim=i-1;break;}
            window=&input->windows[victim];if(!window->data)return FILL_FAILED;
        }
    }
    window->size=0;
    uint64_t begin=offset-(offset%READ_WINDOW),remaining=input->reader.size-begin;
    uint32_t size=remaining>READ_WINDOW?READ_WINDOW:(uint32_t)remaining;
    uint32_t done=0;
    while(done<size) {
        unsigned flags=atomic_load_explicit(&input->control->flags,memory_order_acquire);
        if(flags&READ_PAUSED)return FILL_PAUSED;
        if(flags&READ_STOPPED)return FILL_FAILED;
        uint32_t want=size-done;
        int got=input->callbacks.readOffset(input->callbacks.objectPointer,window->data+done,begin+done,want);
        if(got<=0 || (uint32_t)got>want)return FILL_FAILED;
        done+=(uint32_t)got;
    }
    unsigned flags=atomic_load_explicit(&input->control->flags,memory_order_acquire);
    if(flags&READ_PAUSED)return FILL_PAUSED;
    if(flags&READ_STOPPED)return FILL_FAILED;
    window->begin=begin;window->size=size;promote_window(input,victim);return FILL_OK;
}
static bool read_at(void *context,uint64_t offset,void *data,size_t size)
{
    Mp4Input *input=context;
    if(!input || !input->opened || input->in_callback || (!data && size) ||
        size>UINTPTR_MAX-(uintptr_t)data || offset>input->reader.size ||
        size>input->reader.size-offset)return false;
    input->in_callback=true;
    bool ok=true;
    if(!input->control || input->direct_source || size>=READ_WINDOW)ok=exact_read(input,offset,data,size);
    else {
        unsigned char *cursor=data;
        while(size) {
            unsigned epoch=atomic_load_explicit(&input->control->epoch,memory_order_acquire);
            if(epoch!=input->cache_epoch) {invalidate_windows(input);input->cache_epoch=epoch;}
            unsigned flags=atomic_load_explicit(&input->control->flags,memory_order_acquire);
            if(flags&READ_PAUSED) {invalidate_windows(input);ok=exact_read(input,offset,cursor,size);break;}
            if(!find_window(input,offset)) {
                if(flags&READ_STOPPED) {ok=false;break;}
                int result=fill_window(input,offset);
                if(result==FILL_PAUSED) {invalidate_windows(input);ok=exact_read(input,offset,cursor,size);break;}
                if(result!=FILL_OK) {ok=false;break;}
                continue;
            }
            Mp4ReadWindow *window=&input->windows[0];
            size_t available=window->size-(size_t)(offset-window->begin),take=size<available?size:available;
            memcpy(cursor,window->data+(size_t)(offset-window->begin),take);cursor+=take;offset+=take;size-=take;
        }
    }
    input->in_callback=false;
    return ok;
}

Mp4InputResult mp4_input_open(Mp4Input *input,const char *path,
                              const SceAvPlayerFileReplacement *callbacks)
{
    return mp4_input_open_controlled(input,path,callbacks,NULL);
}
Mp4InputResult mp4_input_open_controlled(Mp4Input *input,const char *path,
                              const SceAvPlayerFileReplacement *callbacks,Mp4ReadControl *control)
{
    if(!input)return MP4_INPUT_INVALID;
    if(input->in_callback)return MP4_INPUT_BUSY;
    if(input->opened || !path || !callbacks || !callbacks->open || !callbacks->close ||
        !callbacks->readOffset || !callbacks->size)return MP4_INPUT_INVALID;
    SceAvPlayerFileReplacement copy=*callbacks;
    input->in_callback=true;
    int result=copy.open(copy.objectPointer,path);
    if(result<0) {input->in_callback=false;return MP4_INPUT_OPEN_ERROR;}
    uint64_t size=copy.size(copy.objectPointer);
    input->callbacks=copy;
    input->control=control;invalidate_windows(input);
    input->cache_epoch=control?atomic_load_explicit(&control->epoch,memory_order_acquire):0;
    input->direct_source=strstr(path,"http://") || strstr(path,"https://");
    input->reader=(Mp4Reader){read_at,input,size};
    input->opened=true;input->in_callback=false;
    return MP4_INPUT_OK;
}

Mp4InputResult mp4_input_close(Mp4Input *input)
{
    if(!input)return MP4_INPUT_INVALID;
    if(input->in_callback)return MP4_INPUT_BUSY;
    if(!input->opened)return MP4_INPUT_INVALID;
    input->opened=false;input->in_callback=true;
    int result=input->callbacks.close(input->callbacks.objectPointer);
    for(unsigned i=0;i<MP4_READ_WINDOWS;++i) {free(input->windows[i].data);input->windows[i]=(Mp4ReadWindow){0};}
    input->control=NULL;input->direct_source=false;
    memset(&input->callbacks,0,sizeof(input->callbacks));
    memset(&input->reader,0,sizeof(input->reader));
    input->in_callback=false;
    return result<0?MP4_INPUT_CLOSE_ERROR:MP4_INPUT_OK;
}
