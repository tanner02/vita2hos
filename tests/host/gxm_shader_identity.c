#define _GNU_SOURCE
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "gxm/shader_identity.h"
static bool fail_allocation;
static void *identity_malloc(size_t n) {return fail_allocation?NULL:malloc(n);}
#define malloc identity_malloc
#include "../../source/gxm_shader_identity.c"
#undef malloc

int main(void)
{
    unsigned char storage[sizeof(SceGxmProgram)+33],copy[sizeof(storage)];
    unsigned char *bytes=storage+1;SceGxmProgram header={0};
    memcpy(&header.magic,"GXP",4);header.size=sizeof(storage)-1;
    memset(storage,0x37,sizeof(storage));memcpy(bytes,&header,sizeof(header));
    memcpy(copy,storage,sizeof(copy));
    SceGxmVertexAttribute attributes[2]={{.streamIndex=1,.offset=4,.format=1,.componentCount=4,.regIndex=3},
        {.streamIndex=2,.offset=8,.format=2,.componentCount=2,.regIndex=7}};
    char *key=gxm_shader_identity((void *)bytes,header.size,"vert",attributes,2);assert(key);
    char *same=gxm_shader_identity((void *)(copy+1),header.size,"vert",attributes,2);
    assert(same && !strcmp(key,same));free(same);
    /* Every declared byte is part of identity, or makes the blob ineligible. */
    for(size_t i=0;i<header.size;++i) {
        bytes[i]^=1;char *changed=gxm_shader_identity((void *)bytes,header.size,"vert",attributes,2);
        assert(!changed || strcmp(key,changed));free(changed);bytes[i]^=1;
    }
    for(unsigned i=0;i<sizeof(attributes);++i) {
        ((unsigned char *)attributes)[i]^=1;
        char *changed=gxm_shader_identity((void *)bytes,header.size,"vert",attributes,2);
        assert(changed && strcmp(key,changed));free(changed);((unsigned char *)attributes)[i]^=1;
    }
    char *changed=gxm_shader_identity((void *)bytes,header.size,"frag",attributes,2);
    assert(changed && strcmp(key,changed));free(changed);
    changed=gxm_shader_identity((void *)bytes,header.size,"vert",attributes,1);
    assert(changed && strcmp(key,changed));free(changed);
    assert(!gxm_shader_identity(NULL,header.size,"vert",NULL,0));
    assert(!gxm_shader_identity((void *)bytes,sizeof(header)-1,"vert",NULL,0));
    assert(!gxm_shader_identity((void *)bytes,header.size-1,"vert",NULL,0));
    assert(!gxm_shader_identity((void *)bytes,header.size,"vert",NULL,1));
    assert(!gxm_shader_identity((void *)bytes,header.size,"vert",attributes,SCE_GXM_MAX_VERTEX_ATTRIBUTES+1));
    char long_name[66];memset(long_name,'x',65);long_name[65]=0;
    assert(!gxm_shader_identity((void *)bytes,header.size,long_name,NULL,0));
    fail_allocation=true;assert(!gxm_shader_identity((void *)bytes,header.size,"vert",attributes,2));fail_allocation=false;
    long page_size=sysconf(_SC_PAGESIZE);assert(page_size>0);size_t page=(size_t)page_size;
    void *pages=mmap(NULL,page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(pages!=MAP_FAILED && !mprotect((char *)pages+page,page,PROT_NONE));
    void *edge=(char *)pages+page-sizeof(header);memcpy(edge,&header,sizeof(header));
    assert(!gxm_shader_identity(edge,sizeof(header),"vert",NULL,0));
    assert(!munmap(pages,page*2));free(key);
    puts("GXP identity: exact GXP/hint/name bytes, relocation independence, unaligned input, guards and OOM fallback PASS");
}
