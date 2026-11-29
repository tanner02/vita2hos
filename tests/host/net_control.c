/* cc -DTEST_THREADED_MUTEX -pthread -Itests/host/stubs -Iinclude -I$VITASDK/arm-vita-eabi/include
 * tests/host/net_control.c source/guest_cleanup.c tests/host/guest_memory_host.c */
#ifndef TEST_THREADED_MUTEX
#define TEST_THREADED_MUTEX
#endif
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <switch.h>
typedef enum {NifmServiceType_User=0} NifmServiceType;
typedef enum {NifmInternetConnectionType_WiFi=1} NifmInternetConnectionType;
typedef enum {NifmInternetConnectionStatus_Connected=4} NifmInternetConnectionStatus;
static unsigned status=4,acquired,released,calls,events[32];
static Result query_failure,config_failure;
static Result nifmInitialize(NifmServiceType type){assert(type==NifmServiceType_User);++acquired;return 0;}
static void nifmExit(void){++released;}
static Result nifmGetInternetConnectionStatus(NifmInternetConnectionType *type,uint32_t *strength,NifmInternetConnectionStatus *out)
{*type=NifmInternetConnectionType_WiFi;*strength=3;*out=(NifmInternetConnectionStatus)status;return query_failure;}
static Result nifmGetCurrentIpConfigInfo(uint32_t *ip,uint32_t *mask,uint32_t *gateway,uint32_t *primary,uint32_t *secondary)
{
    const uint8_t values[5][4]={{192,0,2,17},{255,255,255,0},{192,0,2,1},{1,1,1,1},{8,8,4,4}};
    uint32_t *outputs[5]={ip,mask,gateway,primary,secondary};
    for(unsigned i=0;i<5;++i) {assert(outputs[i]);memcpy(outputs[i],values[i],4);}
    return config_failure;
}
#include "../../source/modules/SceNet.c"
#include "../../source/module.c"
#include "guest_cleanup.h"
int v2h_net_start(void){return 0;}
void v2h_net_stop(void){}
void log_printf(const char *format,...){(void)format;}
#define E(n) ((int)(0x80412100u|(n)))
/* Guest callback validation enforces ARM instruction alignment. */
#define CALLBACK __attribute__((aligned(4)))
static void *CALLBACK record(int event,void *arg){assert(arg==events);assert(calls<32);events[calls++]=(unsigned)event;return NULL;}
static int reg(SceNetCtlCallback cb,void *arg){int id=-1;assert(!sceNetCtlInetRegisterCallback(cb,arg,&id));return id;}
static void fresh(void){sceNetCtlTerm();status=4;query_failure=config_failure=0;calls=0;assert(!sceNetCtlInit());}
static void guards(void)
{
    struct {unsigned char before[16];SceNetCtlInfo info;unsigned char after[16];} box,copy;
    const char *ip[]={"192.0.2.17","255.255.255.0","192.0.2.1","1.1.1.1","8.8.4.4"};
    for(int code=15;code<=19;++code){
        memset(&box,0xa5,sizeof(box));copy=box;memset(&copy.info,0,sizeof(copy.info));
        strcpy((char *)&copy.info,ip[code-15]);assert(!sceNetCtlInetGetInfo(code,&box.info));
        assert(!memcmp(&box,&copy,sizeof(box)));
    }
    for(int code=-1;code<=23;++code){
        if(code>=15 && code<=19)continue;
        memset(&box,0xa5,sizeof(box));copy=box;
        assert(sceNetCtlInetGetInfo(code,&box.info)==(code>=1 && code<=22?E(9):E(6)));
        assert(!memcmp(&box,&copy,sizeof(box)));
    }
    memset(&box,0xa5,sizeof(box));copy=box;config_failure=1;
    assert(sceNetCtlInetGetInfo(15,&box.info)==E(0x88));assert(!memcmp(&box,&copy,sizeof(box)));config_failure=0;
    status=0;assert(sceNetCtlInetGetInfo(15,&box.info)==E(8));assert(!memcmp(&box,&copy,sizeof(box)));status=4;
    assert(sceNetCtlInetGetInfo(15,NULL)==E(7));
}
static int self_id,new_id,reentries;
static void *CALLBACK reenter(int event,void *arg)
{
    (void)arg;assert(event==3);++reentries;
    assert(!sceNetCtlInetUnregisterCallback(self_id));new_id=reg(record,events);assert(new_id==self_id);
    int state=99;assert(!sceNetCtlInetGetState(&state) && state==3);return NULL;
}
static void *CALLBACK restart(int event,void *arg)
{(void)arg;assert(event==3);sceNetCtlTerm();assert(!sceNetCtlInit());return NULL;}
static pthread_mutex_t barrier=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed=PTHREAD_COND_INITIALIZER;
static int entered,allow_exit,blocking_id;
static atomic_int unregister_started,unregister_done;
static void *CALLBACK blocking(int event,void *arg)
{
    (void)arg;assert(event==3);pthread_mutex_lock(&barrier);entered=1;pthread_cond_broadcast(&changed);
    while(!allow_exit)pthread_cond_wait(&changed,&barrier);
    pthread_mutex_unlock(&barrier);return NULL;
}
static void *CALLBACK exiting(int event,void *arg)
{(void)arg;assert(event==3);guest_cleanup_abandon();pthread_exit(NULL);}
static void *check_thread(void *arg){(void)arg;assert(!sceNetCtlCheckCallback());return NULL;}
static void *unregister_thread(void *arg)
{(void)arg;atomic_store(&unregister_started,1);assert(!sceNetCtlInetUnregisterCallback(blocking_id));atomic_store(&unregister_done,1);return NULL;}
int main(void)
{
    int id=77,state=77,result=77;SceNetCtlInfo info;memset(&info,0xa5,sizeof(info));
    assert(sceNetCtlCheckCallback()==E(1));assert(sceNetCtlInetGetState(&state)==E(1) && state==77);
    assert(sceNetCtlInetRegisterCallback(record,events,&id)==E(1) && id==77);
    assert(sceNetCtlInetUnregisterCallback(0)==E(1));
    assert(sceNetCtlInetGetResult(3,&result)==E(1) && result==77);
    assert(sceNetCtlInetGetInfo(15,&info)==E(1));
    fresh();int ids[8];
    assert(sceNetCtlInetRegisterCallback(NULL,events,&id)==E(7) && id==77);
    assert(sceNetCtlInetRegisterCallback((SceNetCtlCallback)(uintptr_t)1,events,&id)==E(7) && id==77);
    assert(sceNetCtlInetRegisterCallback(record,events,NULL)==E(7));
    SceNetCtlNatInfo nat={.size=sizeof(nat)},saved_nat=nat;
    assert(sceNetCtlGetNatInfo(NULL)==E(7));
    assert(sceNetCtlGetNatInfo(&nat)==E(9) && !memcmp(&nat,&saved_nat,sizeof(nat)));
    nat.size=4;saved_nat=nat;
    assert(sceNetCtlGetNatInfo(&nat)==E(0x11) && !memcmp(&nat,&saved_nat,sizeof(nat)));
    for(int i=0;i<8;++i){ids[i]=reg(record,events);assert(ids[i]==i);}
    assert(sceNetCtlInetRegisterCallback(record,events,&id)==E(3) && id==77);
    assert(sceNetCtlInetUnregisterCallback(-1)==E(5));assert(sceNetCtlInetUnregisterCallback(8)==E(5));
    assert(!sceNetCtlInetUnregisterCallback(ids[3]));assert(sceNetCtlInetUnregisterCallback(ids[3])==E(4));
    assert(reg(record,events)==3);fresh();assert(reg(record,events)==0);
    for(int event=1;event<=3;++event){result=77;assert(sceNetCtlInetGetResult(event,&result)==E(9) && result==77);}
    assert(sceNetCtlInetGetResult(0,&result)==E(6));assert(sceNetCtlInetGetResult(4,&result)==E(6));
    assert(sceNetCtlInetGetResult(3,NULL)==E(7));assert(sceNetCtlInetGetState(NULL)==E(7));
    assert(!sceNetCtlCheckCallback() && calls==1 && events[0]==3);
    assert(!sceNetCtlInetGetResult(3,&result) && result==0);
    assert(!sceNetCtlCheckCallback() && calls==1);
    for(status=0;status<4;++status){assert(!sceNetCtlInetGetState(&state) && state==1);assert(!sceNetCtlCheckCallback());}
    assert(calls==2 && events[1]==1);assert(!sceNetCtlInetGetResult(1,&result) && result==E(8));
    status=4;assert(!sceNetCtlCheckCallback() && calls==3 && events[2]==3);
    result=77;assert(sceNetCtlInetGetResult(2,&result)==E(9) && result==77);
    query_failure=1;state=77;assert(sceNetCtlInetGetState(&state)==E(0x88) && state==77);query_failure=0;
    status=5;assert(sceNetCtlInetGetState(&state)==E(0x88) && state==77);status=4;guards();
    fresh();self_id=reg(reenter,NULL);assert(!sceNetCtlCheckCallback() && reentries==1);
    status=0;assert(!sceNetCtlCheckCallback() && calls==1 && events[0]==1);
    fresh();reg(restart,NULL);reg(record,events);assert(!sceNetCtlCheckCallback() && !calls);
    assert(reg(record,events)==0);assert(!sceNetCtlCheckCallback() && calls==1);
    fresh();blocking_id=reg(blocking,NULL);pthread_t checking,removing;
    assert(!pthread_create(&checking,NULL,check_thread,NULL));pthread_mutex_lock(&barrier);
    while(!entered)pthread_cond_wait(&changed,&barrier);
    pthread_mutex_unlock(&barrier);assert(!pthread_create(&removing,NULL,unregister_thread,NULL));
    while(!atomic_load(&unregister_started)){}
    struct timespec pause={0,20000000};nanosleep(&pause,NULL);assert(!atomic_load(&unregister_done));
    pthread_mutex_lock(&barrier);allow_exit=1;pthread_cond_broadcast(&changed);pthread_mutex_unlock(&barrier);
    assert(!pthread_join(checking,NULL));assert(!pthread_join(removing,NULL));assert(atomic_load(&unregister_done));
    status=0;assert(!sceNetCtlCheckCallback());
    fresh();id=reg(exiting,NULL);assert(!pthread_create(&checking,NULL,check_thread,NULL));
    assert(!pthread_join(checking,NULL));assert(!sceNetCtlInetUnregisterCallback(id));
    assert(!sceNetCtlInetGetState(&state) && state==3);sceNetCtlTerm();
    assert(sceNetCtlCheckCallback()==E(1));assert(acquired==released);
    assert(module_get_func_export(0xc6083ae1,0xdffc3ed4)==(void *)sceNetCtlCheckCallback);
    puts("Net control: errors, slots, state/events/results, guarded IPv4 info, reentry/generation and callback lifetime passed.");
}
