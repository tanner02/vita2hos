#include "mp4_input.h"
#include <limits.h>
#include <string.h>

#if UINTPTR_MAX == UINT32_MAX
_Static_assert(sizeof(SceAvPlayerFileReplacement)==20,"MP4 file callback ABI");
#endif

static bool read_at(void *context,uint64_t offset,void *data,size_t size)
{
    Mp4Input *input=context;
    if(!input || !input->opened || input->in_callback || (!data && size) ||
        size>UINTPTR_MAX-(uintptr_t)data || offset>input->reader.size ||
        size>input->reader.size-offset)return false;
    unsigned char *cursor=data;
    input->in_callback=true;
    bool ok=true;
    while(size) {
        uint32_t want=size>INT_MAX?INT_MAX:(uint32_t)size;
        int got=input->callbacks.readOffset(input->callbacks.objectPointer,cursor,offset,want);
        if(got<=0 || (uint32_t)got>want) {ok=false;break;}
        cursor+=got;offset+=(uint32_t)got;size-=(uint32_t)got;
    }
    input->in_callback=false;
    return ok;
}

Mp4InputResult mp4_input_open(Mp4Input *input,const char *path,
                              const SceAvPlayerFileReplacement *callbacks)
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
    memset(&input->callbacks,0,sizeof(input->callbacks));
    memset(&input->reader,0,sizeof(input->reader));
    input->in_callback=false;
    return result<0?MP4_INPUT_CLOSE_ERROR:MP4_INPUT_OK;
}
