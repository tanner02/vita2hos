#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "netcheck_dialog.h"

#define ERROR(n) ((int)(0x80020400u|(n)))
#define NET_ERROR(n) ((int)(0x80100c00u|(n)))
static uint32_t process_sdk=0x03600000;
uint32_t v2h_process_sdk_version(void){return process_sdk;}
static void prepare(V2hNetCheckDialogParam *p,int mode)
{
    memset(p,0,sizeof(*p));p->sdk_version=0x03600000;p->mode=mode;
    p->common.magic=0xc0d1a109u+(uint32_t)(uintptr_t)&p->common;
    p->default_age=-1;
}
typedef struct {
    unsigned char before[16];
    V2hNetCheckDialogResult result;
    unsigned char after[16];
} Guarded;
static void unchanged(Guarded *box,int error)
{
    memset(box,0xa5,sizeof(*box));Guarded saved=*box;
    assert(v2h_netcheck_result(&box->result)==error);
    assert(!memcmp(box,&saved,sizeof(*box)));
}
static void abort_snapshot(void)
{
    Guarded box,expected;memset(&box,0xa5,sizeof(box));expected=box;
    memset(&expected.result,0,sizeof(expected.result));expected.result.result=2;
    assert(!v2h_netcheck_abort());assert(v2h_netcheck_status()==2);
    assert(!v2h_netcheck_result(&box.result));assert(!memcmp(&box,&expected,sizeof(box)));
    assert(!v2h_netcheck_abort());assert(!v2h_netcheck_result(&box.result));
    assert(!memcmp(&box,&expected,sizeof(box)));assert(!v2h_netcheck_term());
}
static void lifecycle(void)
{
    V2hNetCheckDialogParam p;Guarded box;prepare(&p,2);
    assert(v2h_netcheck_status()==0);unchanged(&box,ERROR(0x11));
    assert(v2h_netcheck_result(NULL)==ERROR(0x11));
    assert(v2h_netcheck_abort()==ERROR(0x11));assert(v2h_netcheck_term()==ERROR(0x11));
    assert(v2h_netcheck_init(NULL)==ERROR(2));assert(v2h_netcheck_init((void *)1)==ERROR(3));
    assert(!v2h_netcheck_init(&p));assert(v2h_netcheck_init(NULL)==ERROR(1));
    assert(v2h_netcheck_init(&p)==ERROR(1));assert(v2h_netcheck_term()==ERROR(0x10));
    assert(v2h_netcheck_result(NULL)==ERROR(2));unchanged(&box,ERROR(0x10));
    abort_snapshot();assert(v2h_netcheck_status()==0);unchanged(&box,ERROR(0x11));
    for(int mode=1;mode<=7;++mode) {
        prepare(&p,mode);
        if(mode==4)continue; /* Valid PS3 payload exercised below. */
        if(mode==7)p.timeout_us=1;
        assert(!v2h_netcheck_init(&p));
        if(mode&1)v2h_netcheck_update();
        assert(v2h_netcheck_status()==2);
        int error=mode==2 || mode==3?NET_ERROR(6):ERROR(5);
        unchanged(&box,error);assert(!v2h_netcheck_abort());unchanged(&box,error);
        assert(!v2h_netcheck_term());
    }
    assert(!v2h_netcheck_init(&p));v2h_netcheck_finish();
    assert(v2h_netcheck_status()==0);assert(!v2h_netcheck_init(&p));abort_snapshot();
}
static void validation(void)
{
    V2hNetCheckDialogParam p,copy;Guarded box;
    for(int mode=-1;mode<=8;mode+=mode==0?8:1) {
        prepare(&p,mode);assert(v2h_netcheck_init(&p)==NET_ERROR(2));
    }
    prepare(&p,2);p.common.magic=0;assert(v2h_netcheck_init(&p)==ERROR(3));
    p.sdk_version=0;assert(v2h_netcheck_init(&p)==ERROR(3));
    prepare(&p,2);copy=p;assert(v2h_netcheck_init(&copy)==ERROR(3));
    process_sdk=0x01ffffff;assert(!v2h_netcheck_init(&copy));abort_snapshot();
    process_sdk=0x02000000;assert(v2h_netcheck_init(&copy)==ERROR(3));
    process_sdk=0x03600000;
    prepare(&p,2);p.age_count=201;assert(v2h_netcheck_init(&p)==NET_ERROR(1));
    p.age_count=200;assert(!v2h_netcheck_init(&p));abort_snapshot();
    p.age_count=-1;assert(!v2h_netcheck_init(&p));abort_snapshot();
    p.age_count=1;p.ages=1;assert(v2h_netcheck_init(&p)==ERROR(3));
    prepare(&p,2);p.common.infobar=1;assert(v2h_netcheck_init(&p)==ERROR(3));
    p.common.infobar=0;p.common.bg_color=1;assert(v2h_netcheck_init(&p)==ERROR(3));
    p.common.bg_color=0;p.common.dimmer_color=1;assert(v2h_netcheck_init(&p)==ERROR(3));
    prepare(&p,4);assert(v2h_netcheck_init(&p)==NET_ERROR(1));
    p.ps3_param=1;assert(v2h_netcheck_init(&p)==ERROR(3));
    prepare(&p,7);assert(v2h_netcheck_init(&p)==NET_ERROR(8));
    p.timeout_us=1;p.group_name=1;assert(v2h_netcheck_init(&p)==ERROR(3));
    prepare(&p,2);assert(!v2h_netcheck_init(&p));
    assert(v2h_netcheck_result((void *)1)==ERROR(3));abort_snapshot();
    unchanged(&box,ERROR(0x11));
}
static void mappings(void)
{
    size_t page=(size_t)sysconf(_SC_PAGESIZE);
    unsigned char *area=mmap(NULL,page*2,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(area!=MAP_FAILED);assert(!mprotect(area+page,page,PROT_NONE));
    V2hNetCheckDialogParam *p=(void *)(area+page-sizeof(*p));prepare(p,2);
    assert(!mprotect(area,page,PROT_READ));assert(!v2h_netcheck_init(p));
    assert(!mprotect(area,page,PROT_NONE));assert(v2h_netcheck_status()==2);
    /* No retained input pointer is touched when the backend completes. */
    assert(!v2h_netcheck_term());assert(!mprotect(area,page,PROT_READ|PROT_WRITE));
    assert(v2h_netcheck_init((void *)(area+page-sizeof(*p)+4))==ERROR(3));
    prepare(p,2);assert(!v2h_netcheck_init(p));assert(!v2h_netcheck_abort());
    assert(v2h_netcheck_result((void *)(area+page-sizeof(V2hNetCheckDialogResult)+4))==ERROR(3));
    assert(!mprotect(area,page,PROT_READ));assert(v2h_netcheck_result((void *)area)==ERROR(3));
    assert(!v2h_netcheck_term());assert(!munmap(area,page*2));
    /* Guest-pointer payloads require representable addresses on a 64-bit host. */
    void *low=mmap((void *)0x20000000,page,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(low!=MAP_FAILED && (uintptr_t)low<=UINT32_MAX-page);
    memset(low,0,page);V2hNetCheckDialogParam param;prepare(&param,4);param.ps3_param=(uint32_t)(uintptr_t)low;
    assert(!v2h_netcheck_init(&param));assert(v2h_netcheck_status()==2);Guarded box;unchanged(&box,ERROR(5));
    assert(!v2h_netcheck_term());assert(!munmap(low,page));
}
static pthread_barrier_t start;
static int init_results[2];
static void *compete(void *argument)
{
    uintptr_t id=(uintptr_t)argument;V2hNetCheckDialogParam p;prepare(&p,2);
    int r=pthread_barrier_wait(&start);assert(!r || r==PTHREAD_BARRIER_SERIAL_THREAD);
    init_results[id]=v2h_netcheck_init(&p);return NULL;
}
static void concurrent_init(void)
{
    assert(!pthread_barrier_init(&start,NULL,2));pthread_t workers[2];
    for(uintptr_t i=0;i<2;++i)assert(!pthread_create(&workers[i],NULL,compete,(void *)i));
    for(unsigned i=0;i<2;++i)assert(!pthread_join(workers[i],NULL));
    assert((!init_results[0] && init_results[1]==ERROR(1)) || (!init_results[1] && init_results[0]==ERROR(1)));
    abort_snapshot();assert(!pthread_barrier_destroy(&start));
}
int main(void)
{
    lifecycle();validation();mappings();concurrent_init();v2h_netcheck_finish();
    puts("NetCheck ABI, lifecycle, guarded output, backend failure and concurrent-init checks passed");
}
