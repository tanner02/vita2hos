#include <assert.h>
#include <stddef.h>
#include "guest_cleanup.h"
static _Thread_local GuestCleanupFrame *frames;
void guest_cleanup_push(GuestCleanupFrame *frame,void (*function)(void *),void *context)
{
    assert(frame && function);
    *frame=(GuestCleanupFrame){frames,function,context};frames=frame;
}
void guest_cleanup_pop(GuestCleanupFrame *frame)
{
    assert(frames==frame);
    frames=frame->previous;
}
void guest_cleanup_abandon(void)
{
    while(frames) {
        GuestCleanupFrame *frame=frames;frames=frame->previous;
        frame->function(frame->context);
    }
}
