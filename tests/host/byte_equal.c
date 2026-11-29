#define _GNU_SOURCE
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
#include "byte_equal.h"
int main(void)
{
    assert(v2h_bytes_equal(NULL,NULL,0));
    unsigned char a[1024],b[1024];
    for(unsigned x=0;x<16;++x)for(unsigned y=0;y<16;++y)for(unsigned n=0;n<=257;++n) {
        for(unsigned i=0;i<n;++i)a[x+i]=b[y+i]=(unsigned char)(i*37);
        assert(v2h_bytes_equal(a+x,b+y,n));
        for(unsigned i=0;i<n;++i) {
            b[y+i]^=0x80;assert(!v2h_bytes_equal(a+x,b+y,n));b[y+i]^=0x80;
        }
    }
    size_t page=(size_t)sysconf(_SC_PAGESIZE);assert(page>=512);
    unsigned char *p=mmap(NULL,page*3,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    unsigned char *q=mmap(NULL,page*3,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(p!=MAP_FAILED && q!=MAP_FAILED);
    assert(!mprotect(p+page,page,PROT_READ|PROT_WRITE));assert(!mprotect(q+page,page,PROT_READ|PROT_WRITE));
    memset(p+page,0x31,page);memset(q+page,0x31,page);
    for(unsigned n=0;n<=page;++n) {
        assert(v2h_bytes_equal(p+2*page-n,q+2*page-n,n));
        assert(v2h_bytes_equal(p+page,q+page,n));
        if(n) {q[2*page-1]^=1;assert(!v2h_bytes_equal(p+2*page-n,q+2*page-n,n));q[2*page-1]^=1;}
    }
    for(size_t i=0;i<page;++i) {
        q[page+i]^=1;
        assert(!v2h_bytes_equal(p+page,q+page,page));
        q[page+i]^=1;
    }
    assert(!munmap(p,page*3) && !munmap(q,page*3));
    puts("Exact byte equality: all 256 alignment pairs/lengths0..257/every mutation, page-sized head/tail guards and every large-span mutation passed.");
}
