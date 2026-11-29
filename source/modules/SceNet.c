#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include "modules/SceNet.h"
#include "module.h"
#include "log.h"
#include "net_socket.h"
#include "guest_memory.h"
#include "guest_cleanup.h"

/* Error values from the pinned SceNetCtl reference; older VitaSDK headers do
 * not name these codes. Native service errors are not Vita error numbers. */
#define CTL_NOT_INITIALIZED ((int)0x80412101)
#define CTL_NOT_TERMINATED ((int)0x80412102)
#define CTL_CALLBACK_MAX ((int)0x80412103)
#define CTL_ID_NOT_FOUND ((int)0x80412104)
#define CTL_INVALID_ID ((int)0x80412105)
#define CTL_INVALID_CODE ((int)0x80412106)
#define CTL_INVALID_ADDR ((int)0x80412107)
#define CTL_NOT_CONNECTED ((int)0x80412108)
#define CTL_NOT_AVAIL ((int)0x80412109)
#define CTL_INVALID_SIZE ((int)0x80412111)
#define CTL_UNKNOWN_DEVICE ((int)0x80412188)
static Mutex net_lock;
static bool host_ready,net_initialized,ctl_initialized;
typedef struct {SceNetCtlCallback function;void *argument;} CtlCallback;
static CtlCallback ctl_callbacks[8];
/* Firmware serializes callback-table mutation and live-slot dispatch with a
 * recursive lock. Keep that guard separate from IPC/lifecycle net_lock so
 * callbacks can query networking and unregister themselves. */
static Mutex ctl_gate;
static _Thread_local unsigned ctl_gate_depth;
static bool ctl_dispatching;
static uint64_t ctl_generation;
static bool ctl_state_known,ctl_result_known[4];
static int ctl_state,ctl_results[4];
static unsigned ctl_pending;
static void ctl_enter(void)
{if(!ctl_gate_depth)mutexLock(&ctl_gate);++ctl_gate_depth;}
static void ctl_leave(void)
{if(!--ctl_gate_depth)mutexUnlock(&ctl_gate);}
static void ctl_abandon_dispatch(void *unused)
{
    (void)unused;ctl_dispatching=false;
    /* The native thread is about to exit; no HLE stack frame will return. */
    if(ctl_gate_depth) {ctl_gate_depth=0;mutexUnlock(&ctl_gate);}
}
/* Both guards held. Do not reset ctl_dispatching inside a reentrant Term/Init;
 * the outer dispatcher owns that flag until it returns or its thread exits. */
static void ctl_reset_locked(void)
{
    memset(ctl_callbacks,0,sizeof(ctl_callbacks));
    memset(ctl_result_known,0,sizeof(ctl_result_known));
    memset(ctl_results,0,sizeof(ctl_results));
    ctl_state_known=false;ctl_state=SCE_NETCTL_STATE_DISCONNECTED;
    ctl_pending=0;++ctl_generation;
}
static void ctl_event_locked(unsigned event,int result)
{
    ctl_result_known[event]=true;ctl_results[event]=result;
    ctl_pending|=1u<<event;
}
/* Adapt actual host availability to guest observations. Initial availability
 * is a guest IP-obtained event; repeated observations do not manufacture more
 * events. Pending event types coalesce until CheckCallback consumes them. */
static int ctl_refresh_locked(void)
{
    NifmInternetConnectionType type;NifmInternetConnectionStatus status;
    uint32_t strength;
    Result native=nifmGetInternetConnectionStatus(&type,&strength,&status);
    if(R_FAILED(native) || (unsigned)status>4)return CTL_UNKNOWN_DEVICE;
    int state=status==NifmInternetConnectionStatus_Connected ? SCE_NETCTL_STATE_CONNECTED : SCE_NETCTL_STATE_CONNECTING;
    if(!ctl_state_known || state!=ctl_state) {
        if(state==SCE_NETCTL_STATE_CONNECTED)ctl_event_locked(3,0);
        else if(ctl_state_known && ctl_state==SCE_NETCTL_STATE_CONNECTED)
            ctl_event_locked(1,CTL_NOT_CONNECTED);
    }
    ctl_state=state;ctl_state_known=true;return 0;
}

/* Both guest and host are little endian. These pure conversions are usable
 * before NetInit, without acquiring or borrowing any network service. Keep
 * the SDK's exact unsigned types, including the 64-bit r0/r1 return ABI. */
EXPORT(SceNet,0x4C30B03C,unsigned int,sceNetHtonl,unsigned int host32)
{return __builtin_bswap32(host32);}
EXPORT(SceNet,0x12C19209,unsigned long long int,sceNetHtonll,unsigned long long int host64)
{return __builtin_bswap64(host64);}
EXPORT(SceNet,0x9FA3207B,unsigned short int,sceNetHtons,unsigned short int host16)
{return __builtin_bswap16(host16);}
EXPORT(SceNet,0xD2EAA645,unsigned int,sceNetNtohl,unsigned int net32)
{return __builtin_bswap32(net32);}
EXPORT(SceNet,0xFB3336A6,unsigned long long int,sceNetNtohll,unsigned long long int net64)
{return __builtin_bswap64(net64);}
EXPORT(SceNet,0x07845128,unsigned short int,sceNetNtohs,unsigned short int net16)
{return __builtin_bswap16(net16);}

void SceNet_set_host_ready(bool ready)
{ mutexLock(&net_lock);host_ready=ready;mutexUnlock(&net_lock); }
bool SceNet_host_ready(void)
{mutexLock(&net_lock);bool ready=host_ready;mutexUnlock(&net_lock);return ready;}
bool SceNet_is_initialized(void)
{mutexLock(&net_lock);bool active=net_initialized || ctl_initialized;mutexUnlock(&net_lock);return active;}
void SceNet_finish(void)
{
    ctl_enter();
    mutexLock(&net_lock);
    if(ctl_initialized)nifmExit();
    v2h_net_stop();
    ctl_initialized=false;net_initialized=false;
    ctl_reset_locked();
    mutexUnlock(&net_lock);
    ctl_leave();
}
EXPORT(SceNet,0xEB03E265,int,sceNetInit,SceNetInitParam *param)
{
    mutexLock(&net_lock);
    int result=0;
    if(net_initialized)result=(int)SCE_NET_ERROR_EBUSY;
    else if(!guest_memory_range(param,sizeof(*param),GUEST_MEMORY_READ) ||
            !param->memory || param->size<0x4000 || param->flags ||
            (uintptr_t)param->memory>UINTPTR_MAX-(unsigned)param->size)
        result=(int)SCE_NET_ERROR_EINVAL;
    else if(!guest_memory_range(param->memory,(unsigned)param->size,GUEST_MEMORY_READ|GUEST_MEMORY_WRITE))
        result=(int)SCE_NET_ERROR_EFAULT;
    else if(!host_ready)result=(int)SCE_NET_ERROR_ENODEV;
    else {result=v2h_net_start();if(!result)net_initialized=true;}
    mutexUnlock(&net_lock);
    LOG("sceNetInit result=0x%x native_socket_device=borrowed",result);
    return result;
}
EXPORT(SceNet,0xEA3CC286,int,sceNetTerm,void)
{
    mutexLock(&net_lock);
    int result=net_initialized ? 0 : (int)SCE_NET_ERROR_ENOTINIT;
    if(net_initialized)v2h_net_stop();
    net_initialized=false;
    mutexUnlock(&net_lock);
    return result;
}
EXPORT(SceNetCtl,0x495CA1DB,int,sceNetCtlInit,void)
{
    ctl_enter();
    mutexLock(&net_lock);
    int result=0;
    if(ctl_initialized)result=CTL_NOT_TERMINATED;
    else {
        Result native=nifmInitialize(NifmServiceType_User);
        if(R_FAILED(native))result=CTL_UNKNOWN_DEVICE;
        else {ctl_reset_locked();ctl_initialized=true;}
    }
    mutexUnlock(&net_lock);
    ctl_leave();
    LOG("sceNetCtlInit result=0x%x",result);
    return result;
}
EXPORT(SceNetCtl,0xCD188648,void,sceNetCtlTerm,void)
{
    ctl_enter();
    mutexLock(&net_lock);
    if(ctl_initialized){nifmExit();ctl_initialized=false;ctl_reset_locked();}
    mutexUnlock(&net_lock);
    ctl_leave();
}
EXPORT(SceNetCtl,0x6D26AC68,int,sceNetCtlInetGetState,int *state)
{
    mutexLock(&net_lock);
    int result=0;
    if(!ctl_initialized)result=CTL_NOT_INITIALIZED;
    else if(!guest_memory_range(state,sizeof(*state),GUEST_MEMORY_WRITE))result=CTL_INVALID_ADDR;
    else {
        result=ctl_refresh_locked();if(!result)*state=ctl_state;
    }
    mutexUnlock(&net_lock);
    return result;
}
EXPORT(SceNetCtl,0xEAEE6185,int,sceNetCtlInetRegisterCallback,SceNetCtlCallback func,void *arg,int *cid)
{
    ctl_enter();
    mutexLock(&net_lock);
    int result=0;
    if(!ctl_initialized)result=CTL_NOT_INITIALIZED;
    else if(!guest_memory_function((uintptr_t)func) ||
            !guest_memory_range(cid,sizeof(*cid),GUEST_MEMORY_WRITE))result=CTL_INVALID_ADDR;
    else {
        unsigned i=0;while(i<8 && ctl_callbacks[i].function)++i;
        if(i==8)result=CTL_CALLBACK_MAX;
        else {ctl_callbacks[i]=(CtlCallback){func,arg};*cid=(int)i;}
    }
    mutexUnlock(&net_lock);
    ctl_leave();
    return result;
}
EXPORT(SceNetCtl,0xD0C3BF3F,int,sceNetCtlInetUnregisterCallback,int cid)
{
    ctl_enter();
    mutexLock(&net_lock);
    int result=0;
    if(!ctl_initialized)result=CTL_NOT_INITIALIZED;
    else if(cid<0 || cid>=8)result=CTL_INVALID_ID;
    else if(!ctl_callbacks[cid].function)result=CTL_ID_NOT_FOUND;
    else ctl_callbacks[cid]=(CtlCallback){0};
    mutexUnlock(&net_lock);
    ctl_leave();
    return result;
}

EXPORT(SceNetCtl,0x6B20EC02,int,sceNetCtlInetGetResult,int eventType,int *errorCode)
{
    mutexLock(&net_lock);int result=0;
    if(!ctl_initialized)result=CTL_NOT_INITIALIZED;
    else if(!guest_memory_range(errorCode,sizeof(*errorCode),GUEST_MEMORY_WRITE))result=CTL_INVALID_ADDR;
    else if(eventType<1 || eventType>3)result=CTL_INVALID_CODE;
    else if(!ctl_result_known[eventType])result=CTL_NOT_AVAIL;
    else *errorCode=ctl_results[eventType];
    mutexUnlock(&net_lock);return result;
}

EXPORT(SceNetCtl,0xB26D07F3,int,sceNetCtlInetGetInfo,int code,SceNetCtlInfo *info)
{
    mutexLock(&net_lock);int result=0;
    if(!ctl_initialized)result=CTL_NOT_INITIALIZED;
    else if(!guest_memory_range(info,sizeof(*info),GUEST_MEMORY_WRITE))result=CTL_INVALID_ADDR;
    else if(code<1 || code>22)result=CTL_INVALID_CODE;
    else if(code<15 || code>19)result=CTL_NOT_AVAIL;
    else if(!(result=ctl_refresh_locked())) {
        if(ctl_state!=SCE_NETCTL_STATE_CONNECTED)result=CTL_NOT_CONNECTED;
        else {
            uint32_t addresses[5];
            if(R_FAILED(nifmGetCurrentIpConfigInfo(&addresses[0],&addresses[1],&addresses[2],
                                                 &addresses[3],&addresses[4])))result=CTL_UNKNOWN_DEVICE;
            else {
                /* SDK outputs have struct-in_addr byte representation. */
                const uint8_t *address=(const uint8_t *)&addresses[code-15];
                SceNetCtlInfo snapshot={0};
                snprintf(snapshot.ip_address,sizeof(snapshot.ip_address),"%u.%u.%u.%u",
                         (unsigned)address[0],(unsigned)address[1],(unsigned)address[2],(unsigned)address[3]);
                memcpy(info,&snapshot,sizeof(snapshot));
            }
        }
    }
    mutexUnlock(&net_lock);return result;
}

EXPORT(SceNetCtl,0x4DDD6149,int,sceNetCtlGetNatInfo,SceNetCtlNatInfo *natinfo)
{
    mutexLock(&net_lock);int result=CTL_NOT_AVAIL;
    if(!ctl_initialized)result=CTL_NOT_INITIALIZED;
    else if(!guest_memory_range(natinfo,sizeof(*natinfo),GUEST_MEMORY_READ|GUEST_MEMORY_WRITE))result=CTL_INVALID_ADDR;
    else if(natinfo->size!=sizeof(*natinfo))result=CTL_INVALID_SIZE;
    mutexUnlock(&net_lock);return result;
}

EXPORT(SceNetCtl,0xDFFC3ED4,int,sceNetCtlCheckCallback,void)
{
    ctl_enter();mutexLock(&net_lock);
    int result=ctl_initialized ? 0 : CTL_NOT_INITIALIZED;
    if(!result && !ctl_dispatching)result=ctl_refresh_locked();
    if(result || ctl_dispatching) {mutexUnlock(&net_lock);ctl_leave();return result;}
    unsigned pending=ctl_pending;ctl_pending=0;
    uint64_t generation=ctl_generation;
    mutexUnlock(&net_lock);
    if(!pending) {ctl_leave();return 0;}
    ctl_dispatching=true;
    GuestCleanupFrame cleanup;
    guest_cleanup_push(&cleanup,ctl_abandon_dispatch,NULL);
    for(unsigned event=1;event<=3;++event)if(pending&(1u<<event)) {
        for(unsigned i=0;i<8;++i) {
            if(!ctl_initialized || ctl_generation!=generation)goto complete;
            CtlCallback callback=ctl_callbacks[i];
            if(callback.function)callback.function((int)event,callback.argument);
        }
    }
complete:
    guest_cleanup_pop(&cleanup);ctl_dispatching=false;
    ctl_leave();return 0;
}

DECLARE_LIBRARY(SceNet,0x6BF8B2A2);
DECLARE_LIBRARY(SceNetCtl,0xC6083AE1);
