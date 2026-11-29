#include <stdint.h>
#include <string.h>
#include <limits.h>
#include <psp2/net/net.h>
#include "guest_memory.h"
#include "net_socket.h"
#include "module.h"

extern void *sceKernelGetTLSAddr(int key);

/* The Vita provider imports sceKernelGetTLSAddr and requests slot 0x40 for
 * network errno. Its fallback is shared and reports ETLS, rather than exposing
 * native libc errno or a native thread-local address to the guest. */
EXPORT(SceNet,0xE37F34AA,int *,sceNetErrnoLoc,void)
{
    int *slot=sceKernelGetTLSAddr(0x40);
    static int fallback;
    if(slot)return slot;
    fallback=SCE_NET_ETLS;return &fallback;
}
static int publish_result(int result)
{
    if(result<0 && result!=(int)SCE_NET_ERROR_ENOTINIT) {
        unsigned value=(unsigned)result;
        *sceNetErrnoLoc()=(value&0xffffff00u)==0x80410100u?(int)(value&255):SCE_NET_ERETURN;
    }
    return result;
}
static int failure(int number){return publish_result((int)(0x80410100u|(unsigned)number));}
static bool ready(void){return v2h_net_active();}
#define REQUIRE_READY() do {if(!ready())return (int)SCE_NET_ERROR_ENOTINIT;} while(0)

static bool copy_name(char out[32],const char *name)
{
    if(!name)return false;
    for(unsigned i=0;i<31;++i) {
        if(!guest_memory_range(name+i,1,GUEST_MEMORY_READ))return false;
        out[i]=name[i];if(!out[i])return true;
    }
    out[31]=0;return true;
}
static int address_input(SceNetSockaddrIn *out,const SceNetSockaddr *address,unsigned size)
{
    if(size<sizeof(*out) || size>255)return SCE_NET_EINVAL;
    if(!guest_memory_range(address,sizeof(*out),GUEST_MEMORY_READ))return SCE_NET_EFAULT;
    memcpy(out,address,sizeof(*out));return 0;
}
typedef struct AddressOutput {SceNetSockaddr *address;unsigned *size,capacity;} AddressOutput;
static int address_output(AddressOutput *out,SceNetSockaddr *address,unsigned *size,bool optional)
{
    *out=(AddressOutput){0};
    if(!address && optional)return 0;
    if(!address || !guest_memory_range(size,sizeof(*size),GUEST_MEMORY_READ|GUEST_MEMORY_WRITE))return SCE_NET_EFAULT;
    unsigned capacity=*size<sizeof(SceNetSockaddrIn)?*size:sizeof(SceNetSockaddrIn);
    if(capacity && !guest_memory_range(address,capacity,GUEST_MEMORY_WRITE))return SCE_NET_EFAULT;
    *out=(AddressOutput){address,size,capacity};return 0;
}
static void store_address(const AddressOutput *out,const SceNetSockaddrIn *address)
{
    if(!out->address)return;
    if(out->capacity)memcpy(out->address,address,out->capacity);
    *out->size=sizeof(*address);
}
static int buffer_error(const void *data,unsigned size,unsigned permissions)
{
    if(size>INT_MAX)return SCE_NET_EINVAL;
    return size && !guest_memory_range(data,size,permissions)?SCE_NET_EFAULT:0;
}
EXPORT(SceNet,0xF084FCE3,int,sceNetSocket,const char *name,int domain,int type,int protocol)
{
    REQUIRE_READY();char copied[32];
    if(!name)return failure(SCE_NET_EINVAL);
    if(!copy_name(copied,name))return failure(SCE_NET_EFAULT);
    return publish_result(v2h_net_socket(copied,domain,type,protocol));
}
EXPORT(SceNet,0x29822B4D,int,sceNetSocketClose,int id)
{return publish_result(v2h_net_close(id));}
EXPORT(SceNet,0x891C1B9B,int,sceNetSocketAbort,int id,int flags)
{return publish_result(v2h_net_abort(id,flags));}
EXPORT(SceNet,0x1296A94B,int,sceNetBind,int id,const SceNetSockaddr *address,unsigned size)
{
    REQUIRE_READY();SceNetSockaddrIn local;int error=address_input(&local,address,size);
    return error?failure(error):publish_result(v2h_net_bind(id,&local));
}
EXPORT(SceNet,0x11E5B6F6,int,sceNetConnect,int id,const SceNetSockaddr *address,unsigned size)
{
    REQUIRE_READY();SceNetSockaddrIn local;int error=address_input(&local,address,size);
    return error?failure(error):publish_result(v2h_net_connect(id,&local));
}
EXPORT(SceNet,0x7A8DA094,int,sceNetListen,int id,int backlog)
{return publish_result(v2h_net_listen(id,backlog));}
EXPORT(SceNet,0x1ADF9BB1,int,sceNetAccept,int id,SceNetSockaddr *address,unsigned *size)
{
    REQUIRE_READY();AddressOutput out;SceNetSockaddrIn local;
    int error=address_output(&out,address,size,true);if(error)return failure(error);
    int result=v2h_net_accept(id,address?&local:NULL);
    if(result>=0)store_address(&out,&local);
    return publish_result(result);
}
static int socket_name(int id,SceNetSockaddr *address,unsigned *size,bool peer)
{
    REQUIRE_READY();AddressOutput out;SceNetSockaddrIn local;
    int error=address_output(&out,address,size,false);if(error)return failure(error);
    int result=v2h_net_name(id,&local,peer);if(result>=0)store_address(&out,&local);
    return publish_result(result);
}
EXPORT(SceNet,0x2348D353,int,sceNetGetpeername,int id,SceNetSockaddr *address,unsigned *size)
{return socket_name(id,address,size,true);}
EXPORT(SceNet,0x1C66A6DB,int,sceNetGetsockname,int id,SceNetSockaddr *address,unsigned *size)
{return socket_name(id,address,size,false);}
EXPORT(SceNet,0xE3DD8CD9,int,sceNetSend,int id,const void *data,unsigned size,int flags)
{
    REQUIRE_READY();int error=buffer_error(data,size,GUEST_MEMORY_READ);
    return error?failure(error):publish_result(v2h_net_send(id,data,size,flags,NULL));
}
EXPORT(SceNet,0x52DB31D5,int,sceNetSendto,int id,const void *data,unsigned size,int flags,const SceNetSockaddr *to,unsigned tosize)
{
    REQUIRE_READY();SceNetSockaddrIn local;int error=buffer_error(data,size,GUEST_MEMORY_READ);
    if(!error && to)error=address_input(&local,to,tosize);
    return error?failure(error):publish_result(v2h_net_send(id,data,size,flags,to?&local:NULL));
}
EXPORT(SceNet,0x023643B7,int,sceNetRecv,int id,void *data,unsigned size,int flags)
{
    REQUIRE_READY();int error=buffer_error(data,size,GUEST_MEMORY_WRITE);
    return error?failure(error):publish_result(v2h_net_recv(id,data,size,flags,NULL));
}
EXPORT(SceNet,0xB226138B,int,sceNetRecvfrom,int id,void *data,unsigned size,int flags,SceNetSockaddr *from,unsigned *fromsize)
{
    REQUIRE_READY();AddressOutput out;SceNetSockaddrIn local;
    int error=buffer_error(data,size,GUEST_MEMORY_WRITE);
    if(!error)error=address_output(&out,from,fromsize,true);
    if(error)return failure(error);
    int result=v2h_net_recv(id,data,size,flags,from?&local:NULL);
    if(result>=0)store_address(&out,&local);
    return publish_result(result);
}
EXPORT(SceNet,0x69E50BB5,int,sceNetShutdown,int id,int how)
{return publish_result(v2h_net_shutdown(id,how));}
EXPORT(SceNet,0x065505CA,int,sceNetSetsockopt,int id,int level,int option,const void *data,unsigned size)
{
    REQUIRE_READY();int error=buffer_error(data,size,GUEST_MEMORY_READ);
    return error?failure(error):publish_result(v2h_net_set_option(id,level,option,data,size));
}
EXPORT(SceNet,0xBA652062,int,sceNetGetsockopt,int id,int level,int option,void *data,unsigned *size)
{
    REQUIRE_READY();
    if(!guest_memory_range(size,sizeof(*size),GUEST_MEMORY_READ|GUEST_MEMORY_WRITE))return failure(SCE_NET_EFAULT);
    unsigned capacity=*size;int error=buffer_error(data,capacity,GUEST_MEMORY_WRITE);
    return error?failure(error):publish_result(v2h_net_get_option(id,level,option,data,size));
}
EXPORT(SceNet,0xF9D102AE,int,sceNetEpollCreate,const char *name,int flags)
{
    REQUIRE_READY();char copied[32];if(!name)return failure(SCE_NET_EINVAL);
    if(!copy_name(copied,name))return failure(SCE_NET_EFAULT);
    return publish_result(v2h_net_epoll_create(copied,flags));
}
EXPORT(SceNet,0x4C8764AC,int,sceNetEpollControl,int id,int operation,int socket_id,SceNetEpollEvent *event)
{
    REQUIRE_READY();SceNetEpollEvent local;
    if(operation!=SCE_NET_EPOLL_CTL_DEL) {
        if(!guest_memory_range(event,sizeof(*event),GUEST_MEMORY_READ))return failure(SCE_NET_EFAULT);
        memcpy(&local,event,sizeof(local));
    }
    return publish_result(v2h_net_epoll_control(id,operation,socket_id,operation==SCE_NET_EPOLL_CTL_DEL?NULL:&local));
}
EXPORT(SceNet,0x45CE337D,int,sceNetEpollWait,int id,SceNetEpollEvent *events,int capacity,int timeout)
{
    REQUIRE_READY();
    if(capacity<=0 || capacity>1024)return failure(SCE_NET_EINVAL);
    if(!guest_memory_range(events,(unsigned)capacity*sizeof(*events),GUEST_MEMORY_WRITE))return failure(SCE_NET_EFAULT);
    return publish_result(v2h_net_epoll_wait(id,events,capacity,timeout));
}
EXPORT(SceNet,0x7915CAF3,int,sceNetEpollDestroy,int id)
{return publish_result(v2h_net_epoll_close(id));}
EXPORT(SceNet,0x93FCC4E8,int,sceNetEpollAbort,int id,int flags)
{return publish_result(v2h_net_epoll_abort(id,flags));}
