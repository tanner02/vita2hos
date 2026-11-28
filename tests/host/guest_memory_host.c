/* Linux mapping query for host integration tests, not a Horizon substitute. */
#include <stdio.h>
#include <inttypes.h>
#include "guest_memory.h"
static bool host_query(uintptr_t address,GuestMemoryRegion *out)
{
    FILE *maps=fopen("/proc/self/maps","r");if(!maps)return false;
    char line[512],permissions[5];uint64_t begin,end;bool found=false;
    while(fgets(line,sizeof(line),maps)) {
        if(sscanf(line,"%" SCNx64 "-%" SCNx64 " %4s",&begin,&end,permissions)!=3)continue;
        if(begin<=address && (uint64_t)address<end) {
            *out=(GuestMemoryRegion){begin,end-begin,(permissions[0]=='r'?1u:0u)|(permissions[1]=='w'?2u:0u)|(permissions[2]=='x'?4u:0u)};
            found=true;break;
        }
    }
    fclose(maps);return found;
}
#define GUEST_MEMORY_QUERY host_query
#include "../../source/guest_memory.c"
