#include <switch.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include "net_socket.h"
#include "net_errno.h"
#include "net_datagram.h"

#define NET_OBJECTS 1024
#define NET_WAIT_SLICE_MS 25
enum {NET_SOCKET,NET_EPOLL};
typedef struct NetObject NetObject;
typedef struct NetRegistration {
    struct NetRegistration *next;
    NetObject *socket;
    int id;
    uint32_t events;
    uint64_t revision;
    SceNetEpollData data;
    V2hDatagramPoll datagram_poll;
} NetRegistration;
struct NetObject {
    unsigned references,kind;
    uint64_t generation;
    int fd,type;
    bool nonblocking;
    atomic_bool closed;
    atomic_uint abort_epoch;
    NetRegistration *entries;
    V2hDatagram *datagram;
};
static Mutex objects_lock;
static NetObject *objects[NET_OBJECTS];
static bool active;
static uint64_t generation;
static uint64_t registration_revision;
static int error_code(int value) {return (int)(UINT32_C(0x80410100)|(unsigned)value);}
static int native_error(void) {return error_code(v2h_net_errno_from_native(errno));}
static uint64_t now_us(void) {return armTicksToNs(armGetSystemTick())/1000;}
bool v2h_net_active(void)
{mutexLock(&objects_lock);bool result=active;mutexUnlock(&objects_lock);return result;}
static void release(NetObject *object)
{
    mutexLock(&objects_lock);bool destroy=--object->references==0;mutexUnlock(&objects_lock);
    if(!destroy)return;
    if(object->datagram)v2h_datagram_destroy(object->datagram);
    else if(object->kind==NET_SOCKET)close(object->fd);
    while(object->entries) {
        NetRegistration *entry=object->entries;object->entries=entry->next;
        release(entry->socket);free(entry);
    }
    free(object);
}
static NetObject *acquire(int id,unsigned kind,int *error)
{
    mutexLock(&objects_lock);NetObject *object=NULL;
    if(!active)*error=error_code(SCE_NET_ENOTINIT);
    else if(id<0 || id>=NET_OBJECTS || !objects[id] || objects[id]->kind!=kind)*error=error_code(SCE_NET_EBADF);
    else {object=objects[id];++object->references;}
    mutexUnlock(&objects_lock);return object;
}
static int publish(NetObject *object)
{
    mutexLock(&objects_lock);int id=error_code(SCE_NET_ENOTINIT);
    if(active && object->generation==generation) {
        id=error_code(SCE_NET_EMFILE);
        for(unsigned i=0;i<NET_OBJECTS;++i)if(!objects[i]) {objects[i]=object;id=(int)i;break;}
    }
    mutexUnlock(&objects_lock);
    if(id<0)release(object);
    return id;
}
static NetObject *make_object(unsigned kind,int fd,int type,uint64_t owner_generation)
{
    NetObject *object=calloc(1,sizeof(*object));
    if(object) {
        object->references=1;object->kind=kind;object->fd=fd;object->type=type;object->generation=owner_generation;
        atomic_init(&object->closed,false);atomic_init(&object->abort_epoch,0);
    }
    return object;
}
int v2h_net_start(void)
{
    mutexLock(&objects_lock);int result=active?error_code(SCE_NET_EBUSY):0;
    if(!result){++generation;active=true;}
    mutexUnlock(&objects_lock);return result;
}
void v2h_net_stop(void)
{
    NetObject *retired[NET_OBJECTS];unsigned count=0;
    mutexLock(&objects_lock);active=false;
    for(unsigned i=0;i<NET_OBJECTS;++i)if(objects[i]) {
        atomic_store_explicit(&objects[i]->closed,true,memory_order_release);
        if(objects[i]->datagram)v2h_datagram_close(objects[i]->datagram);
        retired[count++]=objects[i];objects[i]=NULL;
    }
    mutexUnlock(&objects_lock);
    for(unsigned i=0;i<count;++i)release(retired[i]);
}
static int remove_object(int id,unsigned kind)
{
    int error=0;NetObject *object=acquire(id,kind,&error);if(!object)return error;
    NetRegistration *removed=NULL;
    mutexLock(&objects_lock);
    if(objects[id]!=object)error=error_code(SCE_NET_EBADF);
    else {
        objects[id]=NULL;atomic_store_explicit(&object->closed,true,memory_order_release);
        if(object->datagram)v2h_datagram_close(object->datagram);
        /* An epoll registration belongs to this object, not a future reuse of
         * its numeric ID. Snapshots retain their own references until polled. */
        if(kind==NET_SOCKET)for(unsigned i=0;i<NET_OBJECTS;++i)if(objects[i] && objects[i]->kind==NET_EPOLL) {
            for(NetRegistration **p=&objects[i]->entries;*p;) {
                NetRegistration *entry=*p;
                if(entry->socket!=object){p=&entry->next;continue;}
                *p=entry->next;entry->next=removed;removed=entry;
            }
        }
    }
    mutexUnlock(&objects_lock);
    while(removed){NetRegistration *entry=removed;removed=entry->next;release(entry->socket);free(entry);}
    if(!error)release(object); /* Registry ownership. */
    release(object);return error;
}
int v2h_net_close(int id) {return remove_object(id,NET_SOCKET);}
int v2h_net_epoll_close(int id) {return remove_object(id,NET_EPOLL);}
static int abort_object(int id,unsigned kind,int flags)
{
    int error=0;NetObject *object=acquire(id,kind,&error);if(!object)return error;
    if(flags)error=error_code(SCE_NET_EINVAL);
    else atomic_fetch_add_explicit(&object->abort_epoch,1,memory_order_release);
    release(object);return error;
}
int v2h_net_abort(int id,int flags) {return abort_object(id,NET_SOCKET,flags);}
int v2h_net_epoll_abort(int id,int flags) {return abort_object(id,NET_EPOLL,flags);}
static int interrupted(NetObject *object,unsigned epoch)
{
    if(atomic_load_explicit(&object->closed,memory_order_acquire))return error_code(SCE_NET_EBADF);
    if(atomic_load_explicit(&object->abort_epoch,memory_order_acquire)!=epoch)return error_code(SCE_NET_ECANCELED);
    return 0;
}
static int wait_socket(NetObject *object,short events,unsigned epoch)
{
    for(;;) {
        int result=interrupted(object,epoch);if(result)return result;
        V2hDatagramPoll token={-1,NULL};if(object->datagram)token=v2h_datagram_poll_begin(object->datagram);
        struct pollfd descriptor={object->datagram?token.fd:object->fd,events,0};
        result=poll(&descriptor,1,NET_WAIT_SLICE_MS);
        if(token.endpoint)v2h_datagram_poll_end(&token);
        if(result<0)return native_error();
        if(result || object->datagram)return interrupted(object,epoch);
    }
}
static bool would_block(void) {return errno==EAGAIN || errno==EWOULDBLOCK;}
static int native_address(const SceNetSockaddrIn *source,struct sockaddr_in *out)
{
    if(!source)return error_code(SCE_NET_EFAULT);
    if(source->sin_family!=SCE_NET_AF_INET)return error_code(SCE_NET_EAFNOSUPPORT);
    memset(out,0,sizeof(*out));out->sin_family=AF_INET;out->sin_port=source->sin_port;
    memcpy(&out->sin_addr,&source->sin_addr,4);
#ifdef __SWITCH__
    out->sin_len=sizeof(*out);
#endif
    return 0;
}
static void guest_address(const struct sockaddr_in *source,SceNetSockaddrIn *out)
{
    memset(out,0,sizeof(*out));out->sin_len=sizeof(*out);out->sin_family=SCE_NET_AF_INET;
    out->sin_port=source->sin_port;memcpy(&out->sin_addr,&source->sin_addr,4);
}
static int adopt_socket(int fd,int type,uint64_t owner_generation)
{
    int flags=fcntl(fd,F_GETFL,0);
    if(flags<0 || fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0) {int error=native_error();close(fd);return error;}
    NetObject *object=make_object(NET_SOCKET,fd,type,owner_generation);
    if(!object){close(fd);return error_code(SCE_NET_ENOMEM);}
    if(type==SCE_NET_SOCK_DGRAM || type==SCE_NET_SOCK_DGRAM_P2P) {
        object->datagram=v2h_datagram_create(fd,type,owner_generation);
        if(!object->datagram){free(object);return error_code(SCE_NET_ENOMEM);}
        object->fd=-1;
    }
    return publish(object);
}
int v2h_net_socket(const char *name,int domain,int type,int protocol)
{
    (void)name;
    mutexLock(&objects_lock);bool ready=active;uint64_t owner_generation=generation;mutexUnlock(&objects_lock);
    if(!ready)return error_code(SCE_NET_ENOTINIT);
    if(domain!=SCE_NET_AF_INET)return error_code(SCE_NET_EAFNOSUPPORT);
    if(type!=SCE_NET_SOCK_STREAM && type!=SCE_NET_SOCK_DGRAM && type!=SCE_NET_SOCK_DGRAM_P2P)return error_code(SCE_NET_EPROTONOSUPPORT);
    if(type==SCE_NET_SOCK_DGRAM_P2P && protocol)return error_code(SCE_NET_EPROTOTYPE);
    if(protocol && protocol!=(type==SCE_NET_SOCK_STREAM?IPPROTO_TCP:IPPROTO_UDP))return error_code(SCE_NET_EPROTONOSUPPORT);
    int fd=socket(AF_INET,type==SCE_NET_SOCK_STREAM?SOCK_STREAM:SOCK_DGRAM,protocol);
    return fd<0?native_error():adopt_socket(fd,type,owner_generation);
}
int v2h_net_bind(int id,const SceNetSockaddrIn *address)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    if(object->datagram)result=v2h_datagram_bind(object->datagram,address);
    else {
        struct sockaddr_in native;result=native_address(address,&native);
        if(!result && bind(object->fd,(struct sockaddr *)&native,sizeof(native))<0)result=native_error();
    }
    release(object);return result;
}
int v2h_net_name(int id,SceNetSockaddrIn *address,bool peer)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    if(object->datagram){result=v2h_datagram_name(object->datagram,address,peer);release(object);return result;}
    struct sockaddr_in native;socklen_t size=sizeof(native);
    if(!address)result=error_code(SCE_NET_EFAULT);
    else if((peer?getpeername(object->fd,(struct sockaddr *)&native,&size):getsockname(object->fd,(struct sockaddr *)&native,&size))<0)result=native_error();
    else guest_address(&native,address);
    release(object);return result;
}
int v2h_net_connect(int id,const SceNetSockaddrIn *address)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    if(object->datagram){result=v2h_datagram_connect(object->datagram,address);release(object);return result;}
    struct sockaddr_in native;result=native_address(address,&native);
    unsigned epoch=atomic_load_explicit(&object->abort_epoch,memory_order_acquire);
    mutexLock(&objects_lock);bool nonblocking=object->nonblocking;mutexUnlock(&objects_lock);
    if(!result && connect(object->fd,(struct sockaddr *)&native,sizeof(native))<0) {
        if(errno!=EINPROGRESS || nonblocking)result=native_error();
        else {
            result=wait_socket(object,POLLOUT,epoch);
            if(!result) {
                int error=0;socklen_t size=sizeof(error);
                if(getsockopt(object->fd,SOL_SOCKET,SO_ERROR,&error,&size)<0)result=native_error();
                else if(error)result=error_code(v2h_net_errno_from_native(error));
            }
        }
    }
    release(object);return result;
}
int v2h_net_listen(int id,int backlog)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    if(object->datagram)result=error_code(SCE_NET_EOPNOTSUPP);
    else if(listen(object->fd,backlog)<0)result=native_error();
    release(object);return result;
}
int v2h_net_accept(int id,SceNetSockaddrIn *address)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    if(object->datagram){release(object);return error_code(SCE_NET_EOPNOTSUPP);}
    unsigned epoch=atomic_load_explicit(&object->abort_epoch,memory_order_acquire);
    mutexLock(&objects_lock);bool nonblocking=object->nonblocking;mutexUnlock(&objects_lock);
    struct sockaddr_in native;socklen_t size=sizeof(native);
    for(;;) {
        result=interrupted(object,epoch);if(result)break;
        int fd=accept(object->fd,(struct sockaddr *)&native,&size);
        if(fd>=0){result=adopt_socket(fd,object->type,object->generation);if(result>=0 && address)guest_address(&native,address);break;}
        if(!would_block() || nonblocking){result=native_error();break;}
        result=wait_socket(object,POLLIN,epoch);if(result)break;
    }
    release(object);return result;
}
static int message_flags(int flags,int *native)
{
    if(flags&~(SCE_NET_MSG_PEEK|SCE_NET_MSG_WAITALL|SCE_NET_MSG_DONTWAIT))return error_code(SCE_NET_EOPNOTSUPP);
    *native=0;
    if(flags&SCE_NET_MSG_PEEK)*native|=MSG_PEEK;
    return 0;
}
int v2h_net_send(int id,const void *data,unsigned size,int flags,const SceNetSockaddrIn *to)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    int native_flags=0;result=message_flags(flags,&native_flags);
    struct sockaddr_in native;if(!result && to)result=native_address(to,&native);
    if(!result && ((flags&(SCE_NET_MSG_PEEK|SCE_NET_MSG_WAITALL)) || size>INT_MAX))result=error_code(SCE_NET_EINVAL);
    if(!result && size && !data)result=error_code(SCE_NET_EFAULT);
    unsigned epoch=atomic_load_explicit(&object->abort_epoch,memory_order_acquire);
    mutexLock(&objects_lock);bool nonblocking=object->nonblocking || (flags&SCE_NET_MSG_DONTWAIT);mutexUnlock(&objects_lock);
#ifdef MSG_NOSIGNAL
    native_flags|=MSG_NOSIGNAL;
#endif
    while(!result) {
        result=interrupted(object,epoch);if(result)break;
        int sent=object->datagram?v2h_datagram_send(object->datagram,data,size,to):
            to?(int)sendto(object->fd,data,size,native_flags,(struct sockaddr *)&native,sizeof(native)):(int)send(object->fd,data,size,native_flags);
        if(sent>=0){result=sent;break;}
        bool again=object->datagram?sent==error_code(SCE_NET_EAGAIN):would_block();
        if(!again || nonblocking){result=object->datagram?sent:native_error();break;}
        result=wait_socket(object,POLLOUT,epoch);
    }
    release(object);return result;
}
int v2h_net_recv(int id,void *data,unsigned size,int flags,SceNetSockaddrIn *from)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    int native_flags=0;result=message_flags(flags,&native_flags);
    if(!result && (size>INT_MAX || ((flags&SCE_NET_MSG_WAITALL) && (flags&SCE_NET_MSG_PEEK))))result=error_code(SCE_NET_EINVAL);
    if(!result && size && !data)result=error_code(SCE_NET_EFAULT);
    unsigned epoch=atomic_load_explicit(&object->abort_epoch,memory_order_acquire),done=0;
    mutexLock(&objects_lock);bool nonblocking=object->nonblocking || (flags&SCE_NET_MSG_DONTWAIT);mutexUnlock(&objects_lock);
    struct sockaddr_in native;
    char empty;
    if(!data)data=&empty;
    bool all=object->type==SCE_NET_SOCK_STREAM && (flags&SCE_NET_MSG_WAITALL);
    while(!result) {
        result=interrupted(object,epoch);if(result)break;
        memset(&native,0,sizeof(native));socklen_t length=sizeof(native);
        int received=object->datagram?v2h_datagram_recv(object->datagram,data,size,flags&SCE_NET_MSG_PEEK,from):
            (int)recvfrom(object->fd,(char *)data+done,size-done,native_flags,(struct sockaddr *)&native,&length);
        if(received>=0) {
            done+=(unsigned)received;
            if(from && !object->datagram) {
                if(object->type==SCE_NET_SOCK_STREAM) {
                    length=sizeof(native);
                    if(getpeername(object->fd,(struct sockaddr *)&native,&length)<0)memset(&native,0,sizeof(native));
                }
                guest_address(&native,from);
            }
            if(!all || !received || done==size){result=(int)done;break;}
            continue;
        }
        bool again=object->datagram?received==error_code(SCE_NET_EAGAIN):would_block();
        if(!again || nonblocking){result=done?(int)done:object->datagram?received:native_error();break;}
        result=wait_socket(object,POLLIN,epoch);
    }
    if(result<0 && done)result=(int)done;
    release(object);return result;
}
int v2h_net_shutdown(int id,int how)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    if(how<0 || how>2)result=error_code(SCE_NET_EINVAL);
    else if(object->datagram)result=v2h_datagram_shutdown(object->datagram,how);
    else if(shutdown(object->fd,how)<0)result=native_error();
    release(object);return result;
}

/* Translate option names at the boundary; Vita BSD values are not native
 * socket constants on every host. Unsupported options fail explicitly. */
static int native_option(int level,int option,int *native_level,int *native_name)
{
    if(level==SCE_NET_SOL_SOCKET) {
        *native_level=SOL_SOCKET;
        switch(option) {
#define OPTION(v,n) case v:*native_name=n;return 0
        OPTION(SCE_NET_SO_REUSEADDR,SO_REUSEADDR);
        OPTION(SCE_NET_SO_KEEPALIVE,SO_KEEPALIVE);
        OPTION(SCE_NET_SO_BROADCAST,SO_BROADCAST);
        OPTION(SCE_NET_SO_SNDBUF,SO_SNDBUF);
        OPTION(SCE_NET_SO_RCVBUF,SO_RCVBUF);
        OPTION(SCE_NET_SO_ERROR,SO_ERROR);
        OPTION(SCE_NET_SO_TYPE,SO_TYPE);
        OPTION(SCE_NET_SO_OOBINLINE,SO_OOBINLINE);
#ifdef SO_REUSEPORT
        OPTION(SCE_NET_SO_REUSEPORT,SO_REUSEPORT);
#endif
        default:break;
        }
    } else if(level==SCE_NET_IPPROTO_TCP) {
        *native_level=IPPROTO_TCP;
        switch(option) {
        OPTION(SCE_NET_TCP_NODELAY,TCP_NODELAY);
        OPTION(SCE_NET_TCP_MAXSEG,TCP_MAXSEG);
        default:break;
        }
    } else if(level==SCE_NET_IPPROTO_IP) {
        *native_level=IPPROTO_IP;
        switch(option) {
        OPTION(SCE_NET_IP_TTL,IP_TTL);
        OPTION(SCE_NET_IP_TOS,IP_TOS);
        default:break;
        }
    }
#undef OPTION
    return error_code(SCE_NET_ENOPROTOOPT);
}
int v2h_net_set_option(int id,int level,int option,const void *value,unsigned size)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    if(!value)result=error_code(SCE_NET_EFAULT);
    else if(size!=sizeof(int))result=error_code(SCE_NET_EINVAL);
    else {
        int setting;memcpy(&setting,value,sizeof(setting));
        if(level==SCE_NET_SOL_SOCKET && option==SCE_NET_SO_NBIO) {
            mutexLock(&objects_lock);object->nonblocking=setting!=0;mutexUnlock(&objects_lock);
        } else if(level==SCE_NET_SOL_SOCKET && (option==SCE_NET_SO_ERROR || option==SCE_NET_SO_TYPE))result=error_code(SCE_NET_ENOPROTOOPT);
        else if(object->datagram)result=v2h_datagram_set_option(object->datagram,level,option,setting);
        else {
            int native_level,native_name;result=native_option(level,option,&native_level,&native_name);
            if(!result && setsockopt(object->fd,native_level,native_name,&setting,sizeof(setting))<0)result=native_error();
        }
    }
    release(object);return result;
}
int v2h_net_get_option(int id,int level,int option,void *value,unsigned *size)
{
    int result=0;NetObject *object=acquire(id,NET_SOCKET,&result);if(!object)return result;
    int setting=0;
    if(!value || !size)result=error_code(SCE_NET_EFAULT);
    else if(*size<sizeof(setting))result=error_code(SCE_NET_EINVAL);
    else if(level==SCE_NET_SOL_SOCKET && option==SCE_NET_SO_NBIO) {
        mutexLock(&objects_lock);setting=object->nonblocking;mutexUnlock(&objects_lock);
    } else if(level==SCE_NET_SOL_SOCKET && option==SCE_NET_SO_TYPE)setting=object->type;
    else if(object->datagram)result=v2h_datagram_get_option(object->datagram,level,option,&setting);
    else {
        int native_level,native_name;result=native_option(level,option,&native_level,&native_name);
        socklen_t length=sizeof(setting);
        if(!result && getsockopt(object->fd,native_level,native_name,&setting,&length)<0)result=native_error();
        if(!result && level==SCE_NET_SOL_SOCKET && option==SCE_NET_SO_ERROR)setting=v2h_net_errno_from_native(setting);
    }
    if(!result){memcpy(value,&setting,sizeof(setting));*size=sizeof(setting);}
    release(object);return result;
}
int v2h_net_epoll_create(const char *name,int flags)
{
    (void)name;
    mutexLock(&objects_lock);bool ready=active;uint64_t owner_generation=generation;mutexUnlock(&objects_lock);
    if(!ready)return error_code(SCE_NET_ENOTINIT);
    if(flags)return error_code(SCE_NET_EINVAL);
    NetObject *object=make_object(NET_EPOLL,-1,0,owner_generation);
    return object?publish(object):error_code(SCE_NET_ENOMEM);
}
int v2h_net_epoll_control(int id,int operation,int socket_id,const SceNetEpollEvent *event)
{
    int result=0;NetObject *epoll=acquire(id,NET_EPOLL,&result);if(!epoll)return result;
    NetObject *socket=acquire(socket_id,NET_SOCKET,&result);
    if(!socket){release(epoll);return result;}
    NetRegistration *added=NULL,*removed=NULL;
    if(operation!=SCE_NET_EPOLL_CTL_ADD && operation!=SCE_NET_EPOLL_CTL_MOD && operation!=SCE_NET_EPOLL_CTL_DEL)result=error_code(SCE_NET_EINVAL);
    else if(operation!=SCE_NET_EPOLL_CTL_DEL) {
        if(!event)result=error_code(SCE_NET_EFAULT);
        else if(event->events&~(SCE_NET_EPOLLIN|SCE_NET_EPOLLOUT|SCE_NET_EPOLLERR|SCE_NET_EPOLLHUP))result=error_code(SCE_NET_EOPNOTSUPP);
        else if(operation==SCE_NET_EPOLL_CTL_ADD && !(added=calloc(1,sizeof(*added))))result=error_code(SCE_NET_ENOMEM);
    }
    mutexLock(&objects_lock);
    if(!result && (atomic_load(&epoll->closed) || atomic_load(&socket->closed)))result=error_code(SCE_NET_EBADF);
    if(!result) {
        NetRegistration **p=&epoll->entries;
        while(*p && (*p)->socket!=socket)p=&(*p)->next;
        if(operation==SCE_NET_EPOLL_CTL_ADD) {
            if(*p)result=error_code(SCE_NET_EEXIST);
            else {
                added->socket=socket;++socket->references;added->id=socket_id;
                added->events=event->events;added->data=event->data;added->revision=++registration_revision;
                *p=added;added=NULL;
            }
        } else if(!*p)result=error_code(SCE_NET_ENOENT);
        else if(operation==SCE_NET_EPOLL_CTL_DEL){removed=*p;*p=removed->next;}
        else {(*p)->events=event->events;(*p)->data=event->data;(*p)->revision=++registration_revision;}
    }
    mutexUnlock(&objects_lock);
    free(added);if(removed){release(removed->socket);free(removed);}
    release(socket);release(epoll);return result;
}
int v2h_net_epoll_wait(int id,SceNetEpollEvent *events,int capacity,int timeout_us)
{
    int result=0;NetObject *epoll=acquire(id,NET_EPOLL,&result);if(!epoll)return result;
    if(!events)result=error_code(SCE_NET_EFAULT);
    else if(capacity<=0 || capacity>NET_OBJECTS || timeout_us< -1)result=error_code(SCE_NET_EINVAL);
    struct pollfd *polls=NULL;
    NetRegistration *snapshot=NULL;
    if(!result) {
        polls=calloc(NET_OBJECTS,sizeof(*polls));snapshot=calloc(NET_OBJECTS,sizeof(*snapshot));
        if(!polls || !snapshot)result=error_code(SCE_NET_ENOMEM);
    }
    unsigned epoch=atomic_load_explicit(&epoll->abort_epoch,memory_order_acquire);
    uint64_t deadline=timeout_us>=0?now_us()+(unsigned)timeout_us:UINT64_MAX;
    while(!result) {
        result=interrupted(epoll,epoch);if(result)break;
        unsigned count=0;
        mutexLock(&objects_lock);
        for(NetRegistration *p=epoll->entries;p;p=p->next) {
            snapshot[count]=*p;++p->socket->references;
            polls[count]=(struct pollfd){p->socket->fd,0,0};
            if(p->socket->datagram) {
                snapshot[count].datagram_poll=v2h_datagram_poll_begin(p->socket->datagram);
                polls[count].fd=snapshot[count].datagram_poll.fd;
            }
            if(p->events&SCE_NET_EPOLLIN)polls[count].events|=POLLIN;
            if(p->events&SCE_NET_EPOLLOUT)polls[count].events|=POLLOUT;
            ++count;
        }
        mutexUnlock(&objects_lock);
        uint64_t now=now_us();
        int delay=deadline==UINT64_MAX?NET_WAIT_SLICE_MS:now>=deadline?0:(int)((deadline-now+999)/1000);
        if(delay>NET_WAIT_SLICE_MS)delay=NET_WAIT_SLICE_MS;
        for(unsigned i=0;i<count;++i)if(snapshot[i].socket->datagram &&
            (v2h_datagram_ready(snapshot[i].socket->datagram)&(snapshot[i].events|SCE_NET_EPOLLERR|SCE_NET_EPOLLHUP)))delay=0;
        int ready=poll(polls,count,delay),poll_error=ready<0?native_error():0;
        result=interrupted(epoll,epoch);
        for(unsigned i=0;i<count;++i)if(snapshot[i].socket->datagram)
            snapshot[i].events=v2h_datagram_ready(snapshot[i].socket->datagram);
        mutexLock(&objects_lock);
        if(!result)for(unsigned i=0;i<count && result<capacity;++i) {
            if((!polls[i].revents && !snapshot[i].socket->datagram) || atomic_load(&snapshot[i].socket->closed))continue;
            NetRegistration *current=epoll->entries;
            while(current && current->revision!=snapshot[i].revision)current=current->next;
            if(!current)continue;
            uint32_t bits=0;
            if(polls[i].revents&POLLIN)bits|=SCE_NET_EPOLLIN;
            if(polls[i].revents&POLLOUT)bits|=SCE_NET_EPOLLOUT;
            if(polls[i].revents&(POLLERR|POLLNVAL))bits|=SCE_NET_EPOLLERR;
            if(polls[i].revents&POLLHUP)bits|=SCE_NET_EPOLLHUP;
            if(snapshot[i].socket->datagram)bits=(bits&~SCE_NET_EPOLLIN)|snapshot[i].events;
            bits&=current->events|SCE_NET_EPOLLERR|SCE_NET_EPOLLHUP;
            if(!bits)continue;
            memset(&events[result],0,sizeof(*events));events[result].events=bits;events[result].data=current->data;++result;
        }
        mutexUnlock(&objects_lock);
        for(unsigned i=0;i<count;++i) {
            if(snapshot[i].datagram_poll.endpoint)v2h_datagram_poll_end(&snapshot[i].datagram_poll);
            release(snapshot[i].socket);
        }
        if(result)break;
        if(poll_error){result=poll_error;break;}
        if(deadline!=UINT64_MAX && now_us()>=deadline)break;
    }
    free(snapshot);free(polls);release(epoll);return result;
}
