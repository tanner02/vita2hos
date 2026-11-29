#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <arpa/inet.h>
#include "module.h"
static _Thread_local int vita_slots[0x101];
static _Thread_local unsigned tls_calls;
static _Thread_local bool no_tls;
void *sceKernelGetTLSAddr(int key)
{assert(key==0x40);++tls_calls;return no_tls?NULL:&vita_slots[key];}
#include "../../source/modules/SceNetSocket.c"
DECLARE_LIBRARY(SceNet,0x6BF8B2A2);
#include "../../source/module.c"

static int err(int number){return (int)(0x80410100u|(unsigned)number);}
static pthread_barrier_t barrier;
static void *thread_errno(void *opaque)
{
    int **slot=opaque;*slot=sceNetErrnoLoc();assert(**slot==0);
    assert(sceNetSocketClose(-1)==err(9));assert(**slot==9);
    int result=pthread_barrier_wait(&barrier);assert(!result || result==PTHREAD_BARRIER_SERIAL_THREAD);
    result=pthread_barrier_wait(&barrier);assert(!result || result==PTHREAD_BARRIER_SERIAL_THREAD);
    assert(**slot==9);return NULL;
}
int main(void)
{
    static const struct {unsigned nid;const void *function;} exports[]={
        {0xE37F34AA,sceNetErrnoLoc},{0xF084FCE3,sceNetSocket},{0x29822B4D,sceNetSocketClose},
        {0x891C1B9B,sceNetSocketAbort},{0x1296A94B,sceNetBind},{0x11E5B6F6,sceNetConnect},
        {0x7A8DA094,sceNetListen},{0x1ADF9BB1,sceNetAccept},{0x2348D353,sceNetGetpeername},
        {0x1C66A6DB,sceNetGetsockname},{0xE3DD8CD9,sceNetSend},{0x52DB31D5,sceNetSendto},
        {0x023643B7,sceNetRecv},{0xB226138B,sceNetRecvfrom},{0x69E50BB5,sceNetShutdown},
        {0x065505CA,sceNetSetsockopt},{0xBA652062,sceNetGetsockopt},{0xF9D102AE,sceNetEpollCreate},
        {0x4C8764AC,sceNetEpollControl},{0x45CE337D,sceNetEpollWait},
        {0x7915CAF3,sceNetEpollDestroy},{0x93FCC4E8,sceNetEpollAbort},
    };
    for(unsigned i=0;i<sizeof(exports)/sizeof(*exports);++i)
        assert(module_get_func_export(0x6bf8b2a2,exports[i].nid)==exports[i].function);
    assert(sceNetErrnoLoc()==&vita_slots[0x40]);vita_slots[0x40]=77;
    unsigned previous_calls=tls_calls;
    assert(sceNetSocket((void *)1,2,2,0)==err(200));
    assert(sceNetRecv(-1,(void *)1,8,0)==err(200));
    assert(sceNetSocketClose(-1)==err(200));assert(vita_slots[0x40]==77 && tls_calls==previous_calls);
    assert(!v2h_net_start());
    assert(sceNetSocket(NULL,2,2,0)==err(22) && vita_slots[0x40]==22);
    assert(sceNetSocket((void *)1,2,2,0)==err(14) && vita_slots[0x40]==14);
    int left=sceNetSocket("left",2,2,0),right=sceNetSocket("right",2,2,0);assert(left>=0 && right>=0);
    assert(vita_slots[0x40]==14); /* Successful calls preserve prior errno. */
    SceNetSockaddrIn a={.sin_len=16,.sin_family=2,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)},b=a;
    assert(sceNetBind(left,(void *)1,15)==err(22));
    assert(sceNetBind(left,(void *)1,16)==err(14));
    assert(!sceNetBind(left,(SceNetSockaddr *)&a,16));assert(!sceNetBind(right,(SceNetSockaddr *)&b,16));
    unsigned size=16;assert(!sceNetGetsockname(left,(SceNetSockaddr *)&a,&size) && size==16);
    size=16;assert(!sceNetGetsockname(right,(SceNetSockaddr *)&b,&size));
    char data[8]={0};assert(sceNetRecv(right,data,8,0x80)==err(35) && *sceNetErrnoLoc()==35);
    assert(sceNetSendto(left,"bytes",5,0,(SceNetSockaddr *)&b,16)==5);
    struct {unsigned char bytes[4],guard[4];} short_address;memset(&short_address,0xa5,sizeof(short_address));
    size=sizeof(short_address.bytes);
    assert(sceNetRecvfrom(right,data,8,0,(SceNetSockaddr *)&short_address,&size)==5);
    assert(!memcmp(data,"bytes",5) && size==16 && !memcmp(short_address.bytes,&a,4));
    for(unsigned i=0;i<4;++i)assert(short_address.guard[i]==0xa5);
    assert(sceNetGetsockname(right,(void *)1,(void *)1)==err(14));
    long page_size=sysconf(_SC_PAGESIZE);assert(page_size>0);
    void *protected=mmap(NULL,(size_t)page_size,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);assert(protected!=MAP_FAILED);
    assert(sceNetSend(left,protected,1,0)==err(14));
    assert(sceNetRecv(right,protected,1,0x80)==err(14));
    assert(sceNetEpollWait(0,protected,INT_MAX,0)==err(22));
    int ep=sceNetEpollCreate("events",0);assert(ep>=0);
    assert(sceNetEpollWait(ep,protected,1,0)==err(14));
    SceNetEpollEvent event={.events=1,.data.u64=UINT64_C(0xaabbccdd11223344)},output;
    assert(!sceNetEpollControl(ep,1,right,&event));
    assert(sceNetSendto(left,"next",4,0,(SceNetSockaddr *)&b,16)==4);
    assert(sceNetEpollWait(ep,&output,1,0)==1 && output.events==1 && output.data.u64==event.data.u64);
    assert(!sceNetEpollControl(ep,3,right,(void *)1)); /* DEL ignores event. */
    assert(!sceNetEpollDestroy(ep));assert(!munmap(protected,(size_t)page_size));
    assert(!pthread_barrier_init(&barrier,NULL,2));pthread_t worker;int *other_slot=NULL;
    assert(!pthread_create(&worker,NULL,thread_errno,&other_slot));
    int result=pthread_barrier_wait(&barrier);assert(!result || result==PTHREAD_BARRIER_SERIAL_THREAD);
    assert(other_slot!=sceNetErrnoLoc());assert(sceNetSocket((void *)1,2,2,0)==err(14));
    result=pthread_barrier_wait(&barrier);assert(!result || result==PTHREAD_BARRIER_SERIAL_THREAD);
    assert(!pthread_join(worker,NULL));assert(!pthread_barrier_destroy(&barrier));
    no_tls=true;assert(*sceNetErrnoLoc()==202);no_tls=false;
    assert(!sceNetSocketClose(left));assert(!sceNetSocketClose(right));v2h_net_stop();
    puts("SceNet exports, guarded buffers, truncated addresses and per-guest TLS errno checks passed.");return 0;
}
