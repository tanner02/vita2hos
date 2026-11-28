#include "guest_memory.h"
#include <string.h>
#ifndef GUEST_MEMORY_QUERY
#include <switch.h>
_Static_assert((unsigned)Perm_R==GUEST_MEMORY_READ && (unsigned)Perm_W==GUEST_MEMORY_WRITE && (unsigned)Perm_X==GUEST_MEMORY_EXECUTE,"memory permission transport");
static bool query(uintptr_t address,GuestMemoryRegion *out)
{
    MemoryInfo info;u32 page;
    if(R_FAILED(svcQueryMemory(&info,&page,address)))return false;
    *out=(GuestMemoryRegion){info.addr,info.size,info.perm};return true;
}
#define GUEST_MEMORY_QUERY query
#endif
static bool region(uintptr_t address,unsigned permissions,uint64_t *available)
{
    GuestMemoryRegion r;
    if(!GUEST_MEMORY_QUERY(address,&r) || r.address>address || r.size>UINT64_MAX-r.address ||
        (uint64_t)address-r.address>=r.size || (r.permissions&permissions)!=permissions)return false;
    *available=r.size-((uint64_t)address-r.address);return true;
}
bool guest_memory_range(const void *data,size_t size,unsigned permissions)
{
    uintptr_t address=(uintptr_t)data;
    if(!data || !permissions || (permissions&~7u) || size>UINTPTR_MAX-address)return false;
    while(size) {
        uint64_t available;
        if(!region(address,permissions,&available))return false;
        size_t n=available<size?(size_t)available:size;
        address+=n;size-=n;
    }
    return true;
}
bool guest_memory_string(char *out,size_t capacity,const char *source)
{
    if(!out || !source || !capacity)return false;
    uintptr_t address=(uintptr_t)source;
    while(capacity) {
        uint64_t available;
        if(!region(address,GUEST_MEMORY_READ,&available))return false;
        size_t n=available<capacity?(size_t)available:capacity;
        if(n>UINTPTR_MAX-address)return false;
        const unsigned char *bytes=(const void *)address;
        for(size_t i=0;i<n;++i) {
            *out++=(char)bytes[i];
            if(!bytes[i])return true;
        }
        address+=n;capacity-=n;
    }
    return false;
}
bool guest_memory_function(uintptr_t address)
{
    if(!address)return false;
    bool thumb=(address&1)!=0;uintptr_t code=address&~(uintptr_t)1;
    if(!thumb && (code&3))return false;
    return guest_memory_range((const void *)code,thumb?2:4,GUEST_MEMORY_EXECUTE);
}
