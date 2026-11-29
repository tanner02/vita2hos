#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "guest_memory.h"

typedef struct {uintptr_t address;unsigned offset;} GuestStackCandidate;
/* Diagnostic heuristic, not an unwind: saved function pointers and data can
 * look like return addresses. Anchor must belong to the calling native
 * thread's live frame, whose mapping the caller keeps alive. Never inspect
 * another running thread. Code candidates are queried, never dereferenced. */
static inline size_t guest_stack_candidates(const void *anchor,size_t bytes,
                                             GuestStackCandidate *out,size_t capacity)
{
    if(!anchor || !out || !capacity || ((uintptr_t)anchor&3))return 0;
    if(bytes>1024)bytes=1024;
    bytes&=~(size_t)3;
    if(capacity>16)capacity=16;
    /* A short readable prefix is still useful near a stack boundary. */
    while(bytes && !guest_memory_range(anchor,bytes,GUEST_MEMORY_READ))bytes=(bytes/2)&~(size_t)3;
    size_t count=0;
    for(size_t at=0;at<bytes && count<capacity;at+=4) {
        uint32_t value;memcpy(&value,(const unsigned char *)anchor+at,4);
        if(!guest_memory_function(value))continue;
        bool seen=false;
        for(size_t i=0;i<count;++i)if(out[i].address==value) {seen=true;break;}
        if(!seen)out[count++]=(GuestStackCandidate){value,(unsigned)at};
    }
    return count;
}
