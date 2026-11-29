/* Owned public-API NetCtl fixture; no external peers. */
#include <stdint.h>
#include <stddef.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#define REPORT "app0:/net-control-probe-v1.txt"
#define ERROR(n) ((uint32_t)(0x80412100u|(n)))
static unsigned char pool[1024*1024] __attribute__((aligned(64)));
static unsigned failed,io_failed,passes,length,ctl_active,net_active;
static char line[160];
static int ids[8],opaque[8]={101,102,103,104,105,106,107,108};
static volatile unsigned callback_errors,seen,callback_count,exit_seen;
static int socket_id=-1,worker=-1;
void *memset(void *destination,int value,size_t size)
{volatile unsigned char *p=destination;for(size_t i=0;i<size;++i)p[i]=(unsigned char)value;return destination;}
static void text(const char *s){while(*s)line[length++]=*s++;}
static void hex(uint32_t value){for(unsigned i=0;i<8;++i)line[length++]="0123456789abcdef"[(value>>(28-4*i))&15];}
static int emit(int fresh)
{
    line[length++]='\n';int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|(fresh?SCE_O_TRUNC:SCE_O_APPEND),0666);
    if(fd<0){io_failed=1;return 0;}int n=sceIoWrite(fd,line,length),r=sceIoClose(fd);
    if(n!=(int)length || r<0){io_failed=1;return 0;}return 1;
}
static int check(int okay,const char *tag,uint32_t value)
{length=0;text(okay?"PASS ":"FAIL ");text(tag);text(" 0x");hex(value);if(okay)++passes;else failed=1;return emit(0)&&okay;}
#define REQUIRE(condition,tag,value) do{if(!check((condition),(tag),(uint32_t)(value)))goto cleanup;}while(0)
static void *callback(int event,void *arg)
{
    unsigned index=8;for(unsigned i=0;i<8;++i)if(arg==&opaque[i])index=i;
    if(index==8 || event!=3){++callback_errors;return NULL;}
    if(opaque[index]!=(int)(101+index) || (seen&(1u<<index)))++callback_errors;
    seen|=1u<<index;++callback_count;
    int state=-1,result=-1;
    if(sceNetCtlInetGetState(&state)!=0 || state!=3 || sceNetCtlInetGetResult(3,&result)!=0 || result!=0)++callback_errors;
    if(index==0 && sceNetCtlInetUnregisterCallback(ids[0])!=0)++callback_errors;
    return NULL;
}
static void *exit_callback(int event,void *arg)
{if(event!=3 || arg!=&exit_seen){++callback_errors;return NULL;}exit_seen=1;sceKernelExitThread(73);return NULL;}
static int worker_entry(SceSize args,void *argp)
{(void)args;(void)argp;return sceNetCtlCheckCallback();}
static int ipv4(const char *s,unsigned char out[4])
{
    for(unsigned i=0;i<4;++i){unsigned n=0,digits=0;while(*s>='0'&&*s<='9'){n=n*10+(unsigned)(*s++-'0');if(++digits>3||n>255)return 0;}
        if(!digits)return 0;
        out[i]=(unsigned char)n;if(i<3){if(*s++!='.')return 0;}else if(*s)return 0;}
    return 1;
}
static int guarded_info(int code,unsigned char address[4])
{
    struct {unsigned char before[16];SceNetCtlInfo info;unsigned char after[16];} box;
    memset(&box,0xa5,sizeof(box));int r=sceNetCtlInetGetInfo(code,&box.info);if(r)return 0;
    for(unsigned i=0;i<16;++i)if(box.before[i]!=0xa5||box.after[i]!=0xa5)return 0;
    const unsigned char *p=(const unsigned char *)&box.info;unsigned end=0;
    while(end<16 && p[end])++end;
    if(end==16)return 0;
    for(unsigned i=end;i<sizeof(box.info);++i)if(p[i])return 0;
    if(!ipv4((const char *)p,address))return 0;
    length=0;text("IP ");line[length++]='1';line[length++]=(char)('0'+code-10);text(" ");text((const char *)p);
    return emit(0);
}
int module_start(SceSize args,void *argp)
{
    (void)args;(void)argp;length=0;text("net-control-probe-v1");if(!emit(1))goto cleanup;
    int r=sceNetCtlInit();if(!r)ctl_active=1;REQUIRE(r==0,"ctl_init",r);
    int state=-1;r=sceNetCtlInetGetState(&state);REQUIRE(r==0&&state==3,"connected_state",state);
    int result=77;r=sceNetCtlInetGetResult(2,&result);REQUIRE((uint32_t)r==ERROR(9)&&result==77,"unobserved_result",r);
    r=sceNetCtlInetGetResult(0,&result);REQUIRE((uint32_t)r==ERROR(6)&&result==77,"invalid_event",r);
    r=sceNetCtlInetGetResult(3,NULL);REQUIRE((uint32_t)r==ERROR(7),"null_result",r);
    r=sceNetCtlInetGetState(NULL);REQUIRE((uint32_t)r==ERROR(7),"null_state",r);
    int spare=77;r=sceNetCtlInetRegisterCallback(NULL,NULL,&spare);REQUIRE((uint32_t)r==ERROR(7)&&spare==77,"null_callback",r);
    r=sceNetCtlInetRegisterCallback(callback,NULL,NULL);REQUIRE((uint32_t)r==ERROR(7),"null_cid",r);
    unsigned slots_ok=1;for(unsigned i=0;i<8;++i){ids[i]=-1;r=sceNetCtlInetRegisterCallback(callback,&opaque[i],&ids[i]);if(r||ids[i]!=(int)i)slots_ok=0;}
    REQUIRE(slots_ok,"eight_lowest_slots",0);
    r=sceNetCtlInetRegisterCallback(callback,NULL,&spare);REQUIRE((uint32_t)r==ERROR(3)&&spare==77,"callback_capacity",r);
    r=sceNetCtlInetUnregisterCallback(-1);REQUIRE((uint32_t)r==ERROR(5),"negative_cid",r);
    r=sceNetCtlInetUnregisterCallback(8);REQUIRE((uint32_t)r==ERROR(5),"high_cid",r);
    r=sceNetCtlInetUnregisterCallback(3);REQUIRE(r==0,"slot_release",r);
    r=sceNetCtlInetUnregisterCallback(3);REQUIRE((uint32_t)r==ERROR(4),"empty_slot",r);
    r=sceNetCtlInetRegisterCallback(callback,&opaque[3],&ids[3]);REQUIRE(r==0&&ids[3]==3,"lowest_slot_reused",ids[3]);
    r=sceNetCtlCheckCallback();REQUIRE(r==0&&!callback_errors&&seen==255&&callback_count==8,"callback_delivery",callback_count);
    r=sceNetCtlInetUnregisterCallback(ids[0]);REQUIRE((uint32_t)r==ERROR(4),"self_unregistered",r);
    for(unsigned i=0;i<4;++i){r=sceNetCtlCheckCallback();if(r)break;}
    REQUIRE(r==0&&!callback_errors&&callback_count==8,"no_duplicate_callbacks",callback_count);
    unsigned char addresses[5][4];const char *tags[5]={"info_15","info_16","info_17","info_18","info_19"};
    for(unsigned i=0;i<5;++i){int okay=guarded_info((int)i+15,addresses[i]);REQUIRE(okay,tags[i],0);}
    SceNetCtlInfo untouched;memset(&untouched,0xa5,sizeof(untouched));
    r=sceNetCtlInetGetInfo(0,&untouched);unsigned clean=1;for(unsigned i=0;i<sizeof(untouched);++i)if(((unsigned char *)&untouched)[i]!=0xa5)clean=0;
    REQUIRE((uint32_t)r==ERROR(6)&&clean,"invalid_info_unchanged",r);
    r=sceNetCtlInetGetInfo(1,&untouched);clean=1;for(unsigned i=0;i<sizeof(untouched);++i)if(((unsigned char *)&untouched)[i]!=0xa5)clean=0;
    REQUIRE((uint32_t)r==ERROR(9)&&clean,"unsupported_info_unchanged",r);
    r=sceNetCtlInetGetInfo(15,NULL);REQUIRE((uint32_t)r==ERROR(7),"null_info",r);
    REQUIRE(addresses[0][0]!=0&&addresses[0][0]!=127&&addresses[0][0]<224,"real_unicast_ip",0);
    SceNetInitParam init={pool,sizeof(pool),0};r=sceNetInit(&init);if(!r)net_active=1;REQUIRE(r==0,"net_init",r);
    socket_id=sceNetSocket("owned_netctl_ip",SCE_NET_AF_INET,SCE_NET_SOCK_STREAM,0);REQUIRE(socket_id>=0,"bind_socket",0);
    SceNetSockaddrIn address={0};address.sin_len=sizeof(address);address.sin_family=SCE_NET_AF_INET;
    for(unsigned i=0;i<4;++i)((unsigned char *)&address.sin_addr.s_addr)[i]=addresses[0][i];
    r=sceNetBind(socket_id,(SceNetSockaddr *)&address,sizeof(address));REQUIRE(r==0,"bind_reported_ip",r);
    SceNetSockaddrIn bound={0};unsigned size=sizeof(bound);r=sceNetGetsockname(socket_id,(SceNetSockaddr *)&bound,&size);
    unsigned matches=r==0&&size==sizeof(bound)&&bound.sin_family==SCE_NET_AF_INET&&sceNetNtohs(bound.sin_port)>0;
    for(unsigned i=0;i<4;++i)if(((unsigned char *)&bound.sin_addr.s_addr)[i]!=addresses[0][i])matches=0;
    REQUIRE(matches,"bound_ip_and_port",0);
    r=sceNetSocketClose(socket_id);if(!r)socket_id=-1;REQUIRE(r==0,"socket_close",r);
    r=sceNetTerm();if(!r)net_active=0;REQUIRE(r==0,"net_term",r);
    sceNetCtlTerm();ctl_active=0;r=sceNetCtlCheckCallback();REQUIRE((uint32_t)r==ERROR(1),"term_not_initialized",r);
    r=sceNetCtlInit();if(!r)ctl_active=1;REQUIRE(r==0,"ctl_reinit",r);
    r=sceNetCtlInetUnregisterCallback(1);REQUIRE((uint32_t)r==ERROR(4),"registrations_cleared",r);
    seen=callback_count=callback_errors=0;ids[1]=-1;r=sceNetCtlInetRegisterCallback(callback,&opaque[1],&ids[1]);
    REQUIRE(r==0&&ids[1]==0,"reinit_lowest_slot",ids[1]);
    r=sceNetCtlCheckCallback();REQUIRE(r==0&&seen==2&&callback_count==1&&!callback_errors,"reinit_initial_event",callback_count);
    sceNetCtlTerm();ctl_active=0;r=sceNetCtlInit();if(!r)ctl_active=1;REQUIRE(r==0,"exit_phase_init",r);
    int exit_cid=-1;r=sceNetCtlInetRegisterCallback(exit_callback,(void *)&exit_seen,&exit_cid);REQUIRE(r==0&&exit_cid==0,"exit_callback_slot",exit_cid);
    worker=sceKernelCreateThread("netctl_exit_worker",worker_entry,0x10000100,16384,0,0,NULL);REQUIRE(worker>0,"worker_create",0);
    r=sceKernelStartThread(worker,0,NULL);REQUIRE(r==0,"worker_start",r);
    int worker_status=-1;unsigned timeout=5000000;r=sceKernelWaitThreadEnd(worker,&worker_status,&timeout);
    if(r){check(0,"worker_wait",(uint32_t)r);for(;;)sceKernelDelayThread(1000000);}
    REQUIRE(worker_status==73&&exit_seen==1&&!callback_errors,"worker_exit_status",worker_status);
    r=sceKernelDeleteThread(worker);if(!r)worker=-1;REQUIRE(r==0,"worker_delete",r);
    length=0;text("WAIT unregister_after_exit");if(!emit(0))goto cleanup;
    r=sceNetCtlInetUnregisterCallback(exit_cid);REQUIRE(r==0,"unregister_after_exit",r);
cleanup:
    if(socket_id>=0){r=sceNetSocketClose(socket_id);check(r==0,"cleanup_socket",(uint32_t)r);}
    if(net_active){r=sceNetTerm();check(r==0,"cleanup_net",(uint32_t)r);}
    if(ctl_active){sceNetCtlTerm();ctl_active=0;}
    if(worker>=0){r=sceKernelDeleteThread(worker);check(r==0,"cleanup_worker",(uint32_t)r);}
    if(!failed&&!io_failed){check(1,"cleanup",0);check(1,"complete",passes+1);}
    int exit_status=failed||io_failed?1:0;sceKernelExitProcess(exit_status);return exit_status;
}
