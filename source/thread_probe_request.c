#include <string.h>
#include "thread_probe_request.h"
static uint64_t little(const unsigned char *bytes,unsigned size)
{
    uint64_t result=0;
    for(unsigned i=0;i<size;++i)result|=(uint64_t)bytes[i]<<(i*8);
    return result;
}
bool thread_probe_request_decode(const void *data,size_t size,uint64_t epoch,
                                 uint64_t previous,ThreadProbeRequest *out)
{
    static const unsigned char magic[8]={'V','2','H','T','H','R','1','\n'};
    if(!data || !out || size!=THREAD_PROBE_REQUEST_SIZE || !epoch)return false;
    const unsigned char *bytes=data;
    if(memcmp(bytes,magic,sizeof(magic)) || little(bytes+8,8)!=epoch)return false;
    uint64_t sequence=little(bytes+16,8),uid=little(bytes+24,4);
    if(sequence<=previous || !uid || uid>INT32_MAX || little(bytes+28,4))return false;
    *out=(ThreadProbeRequest){sequence,(uint32_t)uid};return true;
}
