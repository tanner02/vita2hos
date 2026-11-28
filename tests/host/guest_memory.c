#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "guest_memory.h"
static GuestMemoryRegion regions[8];static unsigned count;static bool failed;
static bool mock_query(uintptr_t address,GuestMemoryRegion *out)
{
    if(failed)return false;
    for(unsigned i=0;i<count;++i)if(address>=regions[i].address && address-regions[i].address<regions[i].size){*out=regions[i];return true;}
    return false;
}
#define GUEST_MEMORY_QUERY mock_query
#include "../../source/guest_memory.c"
int main(void)
{
    char bytes[16]="boundary";uintptr_t p=(uintptr_t)bytes;
    regions[0]=(GuestMemoryRegion){p,4,1};regions[1]=(GuestMemoryRegion){p+4,12,3};count=2;
    assert(guest_memory_range(bytes,16,1));assert(!guest_memory_range(bytes,16,2));
    assert(guest_memory_range(bytes+4,12,3));assert(!guest_memory_range(bytes+4,13,1));
    regions[1]=(GuestMemoryRegion){p+8,8,1};assert(!guest_memory_range(bytes,16,1));
    regions[1]=(GuestMemoryRegion){p+4,12,3};
    assert(!guest_memory_range(NULL,0,1) && !guest_memory_range(bytes,1,0));
    assert(!guest_memory_range(bytes,1,8) && !guest_memory_range((void *)(UINTPTR_MAX-1),4,1));
    char text[16];assert(guest_memory_string(text,sizeof(text),bytes) && !strcmp(text,"boundary"));
    assert(!guest_memory_string(text,8,bytes));regions[1].permissions=0;
    assert(!guest_memory_string(text,sizeof(text),bytes));regions[1].permissions=3;
    bytes[0]=0;assert(guest_memory_string(text,1,bytes) && !text[0]);
    assert(!guest_memory_string(text,0,bytes));
    failed=true;assert(!guest_memory_range(bytes,1,1));failed=false;
    regions[0]=(GuestMemoryRegion){0x1000,4,4};count=1;
    assert(guest_memory_function(0x1000) && guest_memory_function(0x1003));
    regions[0].permissions=1;assert(!guest_memory_function(0x1000));regions[0].permissions=4;
    assert(!guest_memory_function(0x1002) && !guest_memory_function(0x1005) && !guest_memory_function(0));
    regions[0]=(GuestMemoryRegion){UINT64_MAX-3,8,7};
#if UINTPTR_MAX==UINT64_MAX
    assert(!guest_memory_range((void *)(UINTPTR_MAX-2),1,1));
#endif
    long page=sysconf(_SC_PAGESIZE);assert(page>0);
    char *map=mmap(NULL,(size_t)page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(map!=MAP_FAILED && !mprotect(map+page,(size_t)page,PROT_NONE));
    regions[0]=(GuestMemoryRegion){(uintptr_t)map,(uint64_t)page,1};
    memcpy(map+page-3,"OK",3);
    assert(guest_memory_string(text,sizeof(text),map+page-3) && !strcmp(text,"OK"));
    memset(map+page-3,'x',3);assert(!guest_memory_string(text,sizeof(text),map+page-3));
    assert(!munmap(map,(size_t)page*2));puts("Guest mapping and callback validation: PASS");return 0;
}
