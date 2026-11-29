#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "guest_memory.h"
static GuestMemoryRegion regions[4];static unsigned region_count;
static bool query(uintptr_t address,GuestMemoryRegion *out)
{
    for(unsigned i=0;i<region_count;++i)
        if(address>=regions[i].address && address-regions[i].address<regions[i].size) {*out=regions[i];return true;}
    return false;
}
#define GUEST_MEMORY_QUERY query
#include "../../source/guest_memory.c"
#include "guest_stack_candidates.h"
int main(void)
{
    /* Executable candidate ranges deliberately have no host mapping. Any
     * accidental instruction fetch by the scanner would fault. */
    uint32_t words[300]={0x1001,0x1000,0x1001,0x1002,0x2001,0,0xfffffffdu};
    regions[0]=(GuestMemoryRegion){(uintptr_t)words,sizeof(words),GUEST_MEMORY_READ};
    regions[1]=(GuestMemoryRegion){0x1000,0x100,GUEST_MEMORY_EXECUTE};
    regions[2]=(GuestMemoryRegion){0x2000,0x100,GUEST_MEMORY_READ};region_count=3;
    GuestStackCandidate output[18];memset(output,0xa5,sizeof(output));
    assert(guest_stack_candidates(words,28,output,18)==2);
    assert(output[0].address==0x1001 && output[0].offset==0 && output[1].address==0x1000 && output[1].offset==4);
    assert(guest_stack_candidates(words,28,output,1)==1);
    assert(!guest_stack_candidates(NULL,28,output,16));
    assert(!guest_stack_candidates(words,28,NULL,16) && !guest_stack_candidates(words,28,output,0));
    assert(!guest_stack_candidates((char *)words+1,28,output,16));
    assert(!guest_stack_candidates(words,3,output,16));
    regions[0].permissions=GUEST_MEMORY_WRITE;assert(!guest_stack_candidates(words,28,output,16));regions[0].permissions=GUEST_MEMORY_READ;
    for(unsigned i=0;i<300;++i)words[i]=0x1000+(i%64)*4;
    memset(output,0xa5,sizeof(output));unsigned char guard[sizeof(output[16])];memcpy(guard,output+16,sizeof(guard));
    assert(guest_stack_candidates(words,SIZE_MAX,output,18)==16 && !memcmp(output+16,guard,sizeof(guard)));
    memset(words,0,sizeof(words));words[256]=0x1001;
    assert(!guest_stack_candidates(words,sizeof(words),output,16));
    long page=sysconf(_SC_PAGESIZE);assert(page>=1024);
    unsigned char *mapping=mmap(NULL,(size_t)page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(mapping!=MAP_FAILED && !mprotect(mapping+page,(size_t)page,PROT_NONE));
    regions[0]=(GuestMemoryRegion){(uintptr_t)mapping,(size_t)page,GUEST_MEMORY_READ};
    uint32_t value=0x1001;memcpy(mapping+page-4,&value,4);
    assert(guest_stack_candidates(mapping+page-4,1024,output,16)==1 && output[0].address==value);
    assert(!guest_stack_candidates(mapping+page,1024,output,16));
    assert(!munmap(mapping,(size_t)page*2));
    puts("Stack candidates: bounds, deduplication, ARM/Thumb alignment, permissions, guarded stack prefix and no code reads passed.");
}
