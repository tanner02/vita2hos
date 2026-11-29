#include <switch.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "net_datagram.h"
#include "net_errno.h"
#include "net_p2p.h"
#include "net_horizon_cmsg.h"
#include "net_message.h"

#define DATAGRAM_LIMIT 65507u
#define DATAGRAM_PUMP_LIMIT 64
typedef struct DatagramPacket {
    struct DatagramPacket *next;
    SceNetSockaddrIn from;
    unsigned size;
    unsigned char data[];
} DatagramPacket;
typedef struct DatagramEndpoint {
    struct DatagramEndpoint *next;
    unsigned references;
    uint64_t generation;
    int fd;
    bool bound,destination_info;
    int last_broadcast,last_ttl,last_tos;
    int receive_capacity,send_capacity;
    SceNetSockaddrIn local;
    unsigned char *scratch;
    void *message_workspace;
} DatagramEndpoint;
struct V2hDatagram {
    struct V2hDatagram *next;
    DatagramEndpoint *endpoint;
    int type;
    bool closed,bound,connected,read_closed,write_closed;
    bool reuse_address,reuse_port,broadcast,keepalive,oobinline;
    int ttl,tos,send_buffer,receive_buffer;
    unsigned queued_bytes,queued_packets;
    SceNetSockaddrIn local,peer;
    DatagramPacket *head,**tail;
};
/* Lock order is object registry -> datagrams. This subsystem never calls the
 * registry. Native calls under this lock are nonblocking; poll is outside it. */
static Mutex datagrams_lock;
static DatagramEndpoint *endpoints;
static V2hDatagram *contexts;
static unsigned ephemeral_virtual=39999;
static int error_code(int n){return (int)(0x80410100u|(unsigned)n);}
static int native_error(void){return error_code(v2h_net_errno_from_native(errno));}
static bool p2p(const V2hDatagram *context){return context->type==SCE_NET_SOCK_DGRAM_P2P;}
static void address_zero(SceNetSockaddrIn *address)
{memset(address,0,sizeof(*address));address->sin_len=sizeof(*address);address->sin_family=SCE_NET_AF_INET;}
static void native_address(const SceNetSockaddrIn *source,struct sockaddr_in *out)
{
    memset(out,0,sizeof(*out));out->sin_family=AF_INET;out->sin_port=source->sin_port;
    memcpy(&out->sin_addr,&source->sin_addr,4);
#ifdef __SWITCH__
    out->sin_len=sizeof(*out);
#endif
}
static void clear_queue(V2hDatagram *context)
{
    while(context->head){DatagramPacket *p=context->head;context->head=p->next;free(p);}
    context->tail=&context->head;context->queued_bytes=0;context->queued_packets=0;
}
/* All endpoint reference changes occur under datagrams_lock. */
static void endpoint_release(DatagramEndpoint *endpoint)
{
    if(--endpoint->references)return;
    DatagramEndpoint **p=&endpoints;while(*p!=endpoint)p=&(*p)->next;*p=endpoint->next;
    close(endpoint->fd);free(endpoint->scratch);free(endpoint->message_workspace);free(endpoint);
}
V2hDatagram *v2h_datagram_create(int fd,int type,uint64_t generation)
{
    V2hDatagram *context=calloc(1,sizeof(*context));DatagramEndpoint *endpoint=calloc(1,sizeof(*endpoint));
    if(!context || !endpoint){free(context);free(endpoint);close(fd);return NULL;}
    endpoint->references=1;endpoint->generation=generation;endpoint->fd=fd;
    endpoint->last_broadcast=endpoint->last_ttl=endpoint->last_tos=-1;
    address_zero(&endpoint->local);address_zero(&context->local);address_zero(&context->peer);
    context->endpoint=endpoint;context->type=type;context->tail=&context->head;context->ttl=64;
    int initial=131072;socklen_t size=sizeof(initial);
    if(getsockopt(fd,SOL_SOCKET,SO_RCVBUF,&initial,&size)<0)initial=131072;
    context->receive_buffer=initial;
    endpoint->receive_capacity=initial;
    initial=131072;size=sizeof(initial);
    if(getsockopt(fd,SOL_SOCKET,SO_SNDBUF,&initial,&size)<0)initial=131072;
    context->send_buffer=initial;
    endpoint->send_capacity=initial;
    int one=1;
#if defined(IP_PKTINFO)
    endpoint->destination_info=setsockopt(fd,IPPROTO_IP,IP_PKTINFO,&one,sizeof(one))==0;
#elif defined(IP_RECVDSTADDR)
    endpoint->destination_info=setsockopt(fd,IPPROTO_IP,IP_RECVDSTADDR,&one,sizeof(one))==0;
#else
    (void)one;
#endif
    mutexLock(&datagrams_lock);endpoint->next=endpoints;endpoints=endpoint;context->next=contexts;contexts=context;mutexUnlock(&datagrams_lock);
    return context;
}
void v2h_datagram_close(V2hDatagram *context)
{mutexLock(&datagrams_lock);context->closed=true;clear_queue(context);mutexUnlock(&datagrams_lock);}
void v2h_datagram_destroy(V2hDatagram *context)
{
    mutexLock(&datagrams_lock);V2hDatagram **p=&contexts;while(*p!=context)p=&(*p)->next;*p=context->next;
    clear_queue(context);endpoint_release(context->endpoint);mutexUnlock(&datagrams_lock);free(context);
}
static bool address_overlap(uint32_t a,uint32_t b){return !a || !b || a==b;}
static bool bind_conflict(V2hDatagram *self,const SceNetSockaddrIn *address,unsigned virtual_port,bool allow_reuse)
{
    for(V2hDatagram *p=contexts;p;p=p->next) {
        if(p==self || p->closed || !p->bound || p2p(p)!=p2p(self) ||
           p->local.sin_port!=address->sin_port ||
           !address_overlap(p->local.sin_addr.s_addr,address->sin_addr.s_addr))continue;
        if(p2p(p) && p->local.sin_vport!=virtual_port)continue;
        if(!allow_reuse || (!(self->reuse_port && p->reuse_port) && !(self->reuse_address && p->reuse_address)))return true;
    }
    return false;
}
static int validate_local_address(const SceNetSockaddrIn *address)
{
    if(!address->sin_addr.s_addr)return 0;
    if((address->sin_addr.s_addr&0xf0)==0xe0)return error_code(SCE_NET_EADDRNOTAVAIL);
    /* Validate interface ownership without reserving the requested port. */
    int fd=socket(AF_INET,SOCK_DGRAM,0);if(fd<0)return native_error();
    struct sockaddr_in native;native_address(address,&native);native.sin_port=0;
    int result=bind(fd,(struct sockaddr *)&native,sizeof(native))<0?native_error():0;close(fd);return result;
}
static int grow_buffer(DatagramEndpoint *endpoint,int option,int required)
{
    int *capacity=option==SO_RCVBUF?&endpoint->receive_capacity:&endpoint->send_capacity;
    if(required<=*capacity)return 0;
    if(setsockopt(endpoint->fd,SOL_SOCKET,option,&required,sizeof(required))<0)return native_error();
    socklen_t size=sizeof(*capacity);
    if(getsockopt(endpoint->fd,SOL_SOCKET,option,capacity,&size)<0)return native_error();
    return *capacity>=required?0:error_code(SCE_NET_ENOBUFS);
}
static int drain_orphan(DatagramEndpoint *endpoint)
{
    /* Tokens may retain a closed session's native fd. A replacement must not
     * inherit unread kernel packets. Bound the work under continuous input. */
    unsigned char ignored;
    for(unsigned i=0;i<1024;++i) {
        if(recvfrom(endpoint->fd,&ignored,1,0,NULL,NULL)>=0)continue;
        if(errno==EAGAIN || errno==EWOULDBLOCK)return 0;
        return native_error();
    }
    return error_code(SCE_NET_EAGAIN);
}
static int bind_locked(V2hDatagram *context,const SceNetSockaddrIn *address)
{
    if(context->closed)return error_code(SCE_NET_EBADF);
    if(context->bound)return error_code(SCE_NET_EINVAL);
    if(!address)return error_code(SCE_NET_EFAULT);
    if(address->sin_family!=SCE_NET_AF_INET)return error_code(SCE_NET_EAFNOSUPPORT);
    SceNetSockaddrIn local=*address;local.sin_len=sizeof(local);memset(local.sin_zero,0,sizeof(local.sin_zero));
    if(p2p(context)) {
        if(!local.sin_port)return error_code(SCE_NET_EINVAL);
        unsigned requested=__builtin_bswap16(local.sin_vport);
        if(requested>=32768)return error_code(SCE_NET_EACCES);
        if(!requested) {
            unsigned remaining=7232;
            do {
                if(!remaining--)return error_code(SCE_NET_EAGAIN);
                if(ephemeral_virtual<32768 || ephemeral_virtual>39999)ephemeral_virtual=39999;
                local.sin_vport=__builtin_bswap16((uint16_t)ephemeral_virtual--);
            } while(bind_conflict(context,&local,local.sin_vport,false));
        }
    } else local.sin_vport=0;
    if(local.sin_port && bind_conflict(context,&local,local.sin_vport,true))return error_code(SCE_NET_EADDRINUSE);
    int result=validate_local_address(&local);if(result)return result;
    DatagramEndpoint *endpoint=context->endpoint,*shared=NULL;
    if(local.sin_port)for(DatagramEndpoint *p=endpoints;p;p=p->next) {
        if(p==endpoint || !p->bound || p->local.sin_port!=local.sin_port)continue;
        bool used=false;
        for(V2hDatagram *c=contexts;c;c=c->next)if(!c->closed && c->endpoint==p){used=true;break;}
        if(p->generation!=endpoint->generation && used)continue;
        if(!p->destination_info && p->local.sin_addr.s_addr!=local.sin_addr.s_addr)continue;
        if(!used){result=drain_orphan(p);if(result)return result;}
        shared=p;break;
    }
    if(shared) {
        result=grow_buffer(shared,SO_RCVBUF,context->receive_buffer);if(result)return result;
        result=grow_buffer(shared,SO_SNDBUF,context->send_buffer);if(result)return result;
        ++shared->references;shared->generation=endpoint->generation;context->endpoint=shared;endpoint_release(endpoint);endpoint=shared;
    } else {
        struct sockaddr_in native;native_address(&local,&native);
        if(endpoint->destination_info)native.sin_addr.s_addr=INADDR_ANY;
        if(bind(endpoint->fd,(struct sockaddr *)&native,sizeof(native))<0)return native_error();
        socklen_t size=sizeof(native);
        if(getsockname(endpoint->fd,(struct sockaddr *)&native,&size)<0)return native_error();
        endpoint->bound=true;endpoint->local=local;endpoint->local.sin_port=native.sin_port;
    }
    local.sin_port=endpoint->local.sin_port;context->local=local;context->bound=true;
    return 0;
}
int v2h_datagram_bind(V2hDatagram *context,const SceNetSockaddrIn *address)
{mutexLock(&datagrams_lock);int result=bind_locked(context,address);mutexUnlock(&datagrams_lock);return result;}
static int auto_bind(V2hDatagram *context)
{
    if(context->bound)return 0;
    if(p2p(context))return error_code(SCE_NET_EADDRNOTAVAIL);
    SceNetSockaddrIn local;address_zero(&local);return bind_locked(context,&local);
}
static int route_address(const V2hDatagram *context,const SceNetSockaddrIn *to,uint32_t *address,SceNetSockaddrIn *peer)
{
    int fd=socket(AF_INET,SOCK_DGRAM,0);if(fd<0)return native_error();
    struct sockaddr_in native;int result=0,broadcast=context->broadcast;
    if(setsockopt(fd,SOL_SOCKET,SO_BROADCAST,&broadcast,sizeof(broadcast))<0)result=native_error();
    if(!result && context->local.sin_addr.s_addr) {
        native_address(&context->local,&native);native.sin_port=0;
        if(bind(fd,(struct sockaddr *)&native,sizeof(native))<0)result=native_error();
    }
    native_address(to,&native);
    if(!result && connect(fd,(struct sockaddr *)&native,sizeof(native))<0)result=native_error();
    if(!result) {
        socklen_t size=sizeof(native);
        if(getsockname(fd,(struct sockaddr *)&native,&size)<0)result=native_error();else *address=native.sin_addr.s_addr;
        size=sizeof(native);
        if(!result && getpeername(fd,(struct sockaddr *)&native,&size)<0)result=native_error();
        if(!result){*peer=*to;peer->sin_addr.s_addr=native.sin_addr.s_addr;peer->sin_port=native.sin_port;}
    }
    close(fd);return result;
}
int v2h_datagram_connect(V2hDatagram *context,const SceNetSockaddrIn *address)
{
    mutexLock(&datagrams_lock);int result=0;
    if(context->closed)result=error_code(SCE_NET_EBADF);
    else if(!address)result=error_code(SCE_NET_EFAULT);
    else if(address->sin_family!=SCE_NET_AF_INET)result=error_code(SCE_NET_EAFNOSUPPORT);
    else if(p2p(context) && (!address->sin_port || !address->sin_vport || !address->sin_addr.s_addr || (address->sin_addr.s_addr&0xf0)==0xe0))result=error_code(SCE_NET_EADDRNOTAVAIL);
    else if(!(result=auto_bind(context))) {
        uint32_t local=context->local.sin_addr.s_addr;SceNetSockaddrIn peer;
        result=route_address(context,address,&local,&peer);
        if(!result){context->peer=peer;context->connected=true;context->local.sin_addr.s_addr=local;}
    }
    mutexUnlock(&datagrams_lock);return result;
}
int v2h_datagram_name(V2hDatagram *context,SceNetSockaddrIn *address,int peer)
{
    mutexLock(&datagrams_lock);int result=0;
    if(context->closed)result=error_code(SCE_NET_EBADF);
    else if(!address)result=error_code(SCE_NET_EFAULT);
    else if(peer && !context->connected)result=error_code(SCE_NET_ENOTCONN);
    else *address=peer?context->peer:context->local;
    mutexUnlock(&datagrams_lock);return result;
}
static bool match_peer(const V2hDatagram *context,const SceNetSockaddrIn *source)
{
    return !context->connected || (context->peer.sin_addr.s_addr==source->sin_addr.s_addr && context->peer.sin_port==source->sin_port &&
                                  (!p2p(context) || context->peer.sin_vport==source->sin_vport));
}
static V2hDatagram *recipient(DatagramEndpoint *endpoint,uint32_t destination,const SceNetSockaddrIn *source,unsigned virtual_port,bool is_p2p)
{
    V2hDatagram *best=NULL;unsigned best_score=0;
    for(V2hDatagram *p=contexts;p;p=p->next) {
        if(p->closed || !p->bound || p->endpoint!=endpoint || p2p(p)!=is_p2p ||
           (is_p2p && p->local.sin_vport!=virtual_port) ||
           (p->local.sin_addr.s_addr && p->local.sin_addr.s_addr!=destination) || !match_peer(p,source))continue;
        unsigned score=1+(p->local.sin_addr.s_addr?1:0)+(p->connected?2:0);
        if(score>best_score){best=p;best_score=score;}
    }
    return best;
}
static void queue_packet(V2hDatagram *context,const void *data,unsigned size,const SceNetSockaddrIn *source)
{
    if(context->read_closed || context->queued_packets>=1024 || size>(unsigned)context->receive_buffer ||
       context->queued_bytes>(unsigned)context->receive_buffer-size)return;
    DatagramPacket *packet=malloc(sizeof(*packet)+size);if(!packet)return;
    packet->next=NULL;packet->from=*source;packet->size=size;if(size)memcpy(packet->data,data,size);
    *context->tail=packet;context->tail=&packet->next;context->queued_bytes+=size;++context->queued_packets;
}
static int pump(DatagramEndpoint *endpoint)
{
    if(!endpoint->bound)return 0;
    if(!endpoint->scratch && !(endpoint->scratch=malloc(DATAGRAM_LIMIT)))return error_code(SCE_NET_ENOBUFS);
    for(unsigned i=0;i<DATAGRAM_PUMP_LIMIT;++i) {
        struct sockaddr_in native={0};struct iovec vector={endpoint->scratch,DATAGRAM_LIMIT};
        union {struct cmsghdr alignment;unsigned char data[128];} control={0};
        struct msghdr message={0};message.msg_name=&native;message.msg_namelen=sizeof(native);
        message.msg_iov=&vector;message.msg_iovlen=1;message.msg_control=control.data;message.msg_controllen=sizeof(control.data);
        int size=v2h_net_message_receive(endpoint->fd,&message,&endpoint->message_workspace);
        if(size<0){if(size==error_code(SCE_NET_EAGAIN))return 0;return size;}
        if((message.msg_flags&MSG_TRUNC) || (unsigned)size>DATAGRAM_LIMIT ||
           message.msg_namelen<sizeof(native) || native.sin_family!=AF_INET)continue;
        SceNetSockaddrIn source;address_zero(&source);source.sin_port=native.sin_port;source.sin_addr.s_addr=native.sin_addr.s_addr;
        uint32_t destination=endpoint->destination_info?0:endpoint->local.sin_addr.s_addr;
        if(message.msg_controllen>sizeof(control.data))message.msg_controllen=sizeof(control.data);
#ifdef __SWITCH__
        v2h_hos_cmsg_read_ipv4(control.data,message.msg_controllen,IPPROTO_IP,IP_RECVDSTADDR,&destination);
#else
        for(struct cmsghdr *p=CMSG_FIRSTHDR(&message);p;p=CMSG_NXTHDR(&message,p)) {
            size_t offset=(unsigned char *)p-control.data;
            if(p->cmsg_len<CMSG_LEN(0) || offset>message.msg_controllen || p->cmsg_len>message.msg_controllen-offset)break;
            if(p->cmsg_level!=IPPROTO_IP)continue;
#if defined(IP_PKTINFO)
            if(p->cmsg_type==IP_PKTINFO && p->cmsg_len>=CMSG_LEN(sizeof(struct in_pktinfo))) {
                struct in_pktinfo info;memcpy(&info,CMSG_DATA(p),sizeof(info));destination=info.ipi_addr.s_addr;
            }
#elif defined(IP_RECVDSTADDR)
            if(p->cmsg_type==IP_RECVDSTADDR && p->cmsg_len>=CMSG_LEN(sizeof(struct in_addr)))memcpy(&destination,CMSG_DATA(p),sizeof(destination));
#endif
        }
#endif
        V2hP2pPacket decoded;int parsed=v2h_p2p_decode(endpoint->scratch,(unsigned)size,&decoded);
        V2hDatagram *target=NULL;
        if(parsed==V2H_P2P_PACKET) {
            source.sin_vport=__builtin_bswap16(decoded.source_port);
            target=recipient(endpoint,destination,&source,__builtin_bswap16(decoded.destination_port),true);
        }
        if(target)queue_packet(target,decoded.payload,(unsigned)decoded.size,&source);
        else {
            source.sin_vport=0;target=recipient(endpoint,destination,&source,0,false);
            if(target)queue_packet(target,endpoint->scratch,(unsigned)size,&source);
        }
    }
    return 0;
}
int v2h_datagram_recv(V2hDatagram *context,void *data,unsigned size,int peek,SceNetSockaddrIn *from)
{
    mutexLock(&datagrams_lock);int result=0;
    if(context->closed)result=error_code(SCE_NET_EBADF);
    else if(context->read_closed) {if(from)address_zero(from);result=0;}
    else {
        result=context->head?0:pump(context->endpoint);
        if(!result) {
            DatagramPacket *packet=context->head;
            if(!packet)result=error_code(SCE_NET_EAGAIN);
            else {
                unsigned count=size<packet->size?size:packet->size;
                if(count)memcpy(data,packet->data,count);
                if(from)*from=packet->from;
                result=(int)count;
                if(!peek) {
                    context->head=packet->next;if(!context->head)context->tail=&context->head;
                    context->queued_bytes-=packet->size;--context->queued_packets;free(packet);
                }
            }
        }
    }
    mutexUnlock(&datagrams_lock);return result;
}
int v2h_datagram_send(V2hDatagram *context,const void *data,unsigned size,const SceNetSockaddrIn *to)
{
    mutexLock(&datagrams_lock);int result=0;
    SceNetSockaddrIn destination;
    if(context->closed)result=error_code(SCE_NET_EBADF);
    else if(context->write_closed)result=error_code(SCE_NET_EPIPE);
    else if(to && context->connected)result=error_code(SCE_NET_EISCONN);
    else if(!to && !context->connected)result=error_code(SCE_NET_ENOTCONN);
    else {
        destination=to?*to:context->peer;
        if(destination.sin_family!=SCE_NET_AF_INET)result=error_code(SCE_NET_EAFNOSUPPORT);
        else if(p2p(context) && (!destination.sin_port || !destination.sin_vport || !destination.sin_addr.s_addr || (destination.sin_addr.s_addr&0xf0)==0xe0))result=error_code(SCE_NET_EADDRNOTAVAIL);
        else result=auto_bind(context);
    }
    if(!result) {
        unsigned char header[6];unsigned header_size=p2p(context)?(unsigned)v2h_p2p_header(header,__builtin_bswap16(context->local.sin_vport),__builtin_bswap16(destination.sin_vport)):0;
        if(size>DATAGRAM_LIMIT-header_size)result=error_code(SCE_NET_EMSGSIZE);
        else {
            DatagramEndpoint *endpoint=context->endpoint;
            int broadcast=context->broadcast;
            if(endpoint->last_broadcast!=broadcast) {
                if(setsockopt(endpoint->fd,SOL_SOCKET,SO_BROADCAST,&broadcast,sizeof(broadcast))<0)result=native_error();
                else endpoint->last_broadcast=broadcast;
            }
            if(!result && endpoint->last_ttl!=context->ttl) {
                if(setsockopt(endpoint->fd,IPPROTO_IP,IP_TTL,&context->ttl,sizeof(context->ttl))<0)result=native_error();
                else endpoint->last_ttl=context->ttl;
            }
            if(!result && endpoint->last_tos!=context->tos) {
                if(setsockopt(endpoint->fd,IPPROTO_IP,IP_TOS,&context->tos,sizeof(context->tos))<0)result=native_error();
                else endpoint->last_tos=context->tos;
            }
            if(!result) {
                struct sockaddr_in native;native_address(&destination,&native);
                struct iovec vectors[2]={{header,header_size},{(void *)data,size}};
                struct msghdr message={0};message.msg_name=&native;message.msg_namelen=sizeof(native);
                message.msg_iov=header_size?vectors:&vectors[1];message.msg_iovlen=header_size?2:1;
                union {struct cmsghdr alignment;unsigned char data[128];} control;
                if(context->local.sin_addr.s_addr && endpoint->destination_info) {
                    memset(&control,0,sizeof(control));message.msg_control=control.data;
#if defined(__SWITCH__)
                    message.msg_controllen=v2h_hos_cmsg_ipv4(control.data,sizeof(control.data),IPPROTO_IP,IP_SENDSRCADDR,context->local.sin_addr.s_addr);
#elif defined(IP_PKTINFO)
                    message.msg_controllen=CMSG_SPACE(sizeof(struct in_pktinfo));struct cmsghdr *c=CMSG_FIRSTHDR(&message);
                    c->cmsg_level=IPPROTO_IP;c->cmsg_type=IP_PKTINFO;c->cmsg_len=CMSG_LEN(sizeof(struct in_pktinfo));
                    struct in_pktinfo info={0};info.ipi_spec_dst.s_addr=context->local.sin_addr.s_addr;memcpy(CMSG_DATA(c),&info,sizeof(info));
#elif defined(IP_SENDSRCADDR)
                    message.msg_controllen=CMSG_SPACE(sizeof(struct in_addr));struct cmsghdr *c=CMSG_FIRSTHDR(&message);
                    c->cmsg_level=IPPROTO_IP;c->cmsg_type=IP_SENDSRCADDR;c->cmsg_len=CMSG_LEN(sizeof(struct in_addr));
                    memcpy(CMSG_DATA(c),&context->local.sin_addr,sizeof(struct in_addr));
#endif
                }
                int sent=v2h_net_message_send(endpoint->fd,&message,&endpoint->message_workspace);
                if(sent<0)result=sent;
                else if((unsigned)sent!=size+header_size)result=error_code(SCE_NET_EIO);
                else result=(int)size;
            }
        }
    }
    mutexUnlock(&datagrams_lock);return result;
}
int v2h_datagram_shutdown(V2hDatagram *context,int how)
{
    mutexLock(&datagrams_lock);int result=0;
    if(context->closed)result=error_code(SCE_NET_EBADF);
    else if(how<0 || how>2)result=error_code(SCE_NET_EINVAL);
    else if(!context->connected && !p2p(context))result=error_code(SCE_NET_ENOTCONN);
    else {if(how!=1){context->read_closed=true;clear_queue(context);}if(how!=0)context->write_closed=true;}
    mutexUnlock(&datagrams_lock);return result;
}
int v2h_datagram_set_option(V2hDatagram *context,int level,int option,int value)
{
    mutexLock(&datagrams_lock);int result=0;
    if(context->closed)result=error_code(SCE_NET_EBADF);
    else if(level==SCE_NET_SOL_SOCKET) {
        switch(option) {
        case SCE_NET_SO_REUSEADDR:context->reuse_address=value!=0;break;
        case SCE_NET_SO_REUSEPORT:context->reuse_port=value!=0;break;
        case SCE_NET_SO_BROADCAST:context->broadcast=value!=0;break;
        case SCE_NET_SO_KEEPALIVE:context->keepalive=value!=0;break;
        case SCE_NET_SO_OOBINLINE:context->oobinline=value!=0;break;
        case SCE_NET_SO_RCVBUF:case SCE_NET_SO_SNDBUF: {
            int native=option==SCE_NET_SO_RCVBUF?SO_RCVBUF:SO_SNDBUF;socklen_t size=sizeof(value);
            /* Validate/clamp on an owned temporary socket. Shrinking one
             * virtual queue must not shrink its peers' shared native buffer. */
            int fd=socket(AF_INET,SOCK_DGRAM,0);
            if(fd<0)result=native_error();
            else {
                if(setsockopt(fd,SOL_SOCKET,native,&value,sizeof(value))<0 ||
                   getsockopt(fd,SOL_SOCKET,native,&value,&size)<0)result=native_error();
                close(fd);
                if(!result)result=grow_buffer(context->endpoint,native,value);
                if(!result){if(option==SCE_NET_SO_RCVBUF)context->receive_buffer=value;else context->send_buffer=value;}
            }
            break;
        }
        default:result=error_code(SCE_NET_ENOPROTOOPT);break;
        }
    } else if(level==SCE_NET_IPPROTO_IP && option==SCE_NET_IP_TTL) {
        if(value<=0 || value>255)result=error_code(SCE_NET_EINVAL);else context->ttl=value;
    } else if(level==SCE_NET_IPPROTO_IP && option==SCE_NET_IP_TOS) {
        if(value<0 || value>255)result=error_code(SCE_NET_EINVAL);else context->tos=value;
    } else result=error_code(SCE_NET_ENOPROTOOPT);
    mutexUnlock(&datagrams_lock);return result;
}
int v2h_datagram_get_option(V2hDatagram *context,int level,int option,int *value)
{
    mutexLock(&datagrams_lock);int result=0;
    if(context->closed)result=error_code(SCE_NET_EBADF);
    else if(level==SCE_NET_SOL_SOCKET) {
        switch(option) {
        case SCE_NET_SO_REUSEADDR:*value=context->reuse_address;break;
        case SCE_NET_SO_REUSEPORT:*value=context->reuse_port;break;
        case SCE_NET_SO_BROADCAST:*value=context->broadcast;break;
        case SCE_NET_SO_KEEPALIVE:*value=context->keepalive;break;
        case SCE_NET_SO_OOBINLINE:*value=context->oobinline;break;
        case SCE_NET_SO_RCVBUF:*value=context->receive_buffer;break;
        case SCE_NET_SO_SNDBUF:*value=context->send_buffer;break;
        case SCE_NET_SO_ERROR: {
            int native=0;socklen_t size=sizeof(native);
            if(getsockopt(context->endpoint->fd,SOL_SOCKET,SO_ERROR,&native,&size)<0)result=native_error();
            else *value=v2h_net_errno_from_native(native);
            break;
        }
        default:result=error_code(SCE_NET_ENOPROTOOPT);break;
        }
    } else if(level==SCE_NET_IPPROTO_IP && option==SCE_NET_IP_TTL)*value=context->ttl;
    else if(level==SCE_NET_IPPROTO_IP && option==SCE_NET_IP_TOS)*value=context->tos;
    else result=error_code(SCE_NET_ENOPROTOOPT);
    mutexUnlock(&datagrams_lock);return result;
}
V2hDatagramPoll v2h_datagram_poll_begin(V2hDatagram *context)
{
    mutexLock(&datagrams_lock);DatagramEndpoint *endpoint=context->endpoint;++endpoint->references;
    V2hDatagramPoll token={endpoint->fd,endpoint};mutexUnlock(&datagrams_lock);return token;
}
void v2h_datagram_poll_end(V2hDatagramPoll *token)
{mutexLock(&datagrams_lock);endpoint_release(token->endpoint);mutexUnlock(&datagrams_lock);token->endpoint=NULL;token->fd=-1;}
unsigned v2h_datagram_ready(V2hDatagram *context)
{
    mutexLock(&datagrams_lock);unsigned ready=0;
    if(!context->closed) {
        int result=pump(context->endpoint);if(result)ready|=SCE_NET_EPOLLERR;
        if(context->head || context->read_closed)ready|=SCE_NET_EPOLLIN;
        if(context->read_closed && context->write_closed)ready|=SCE_NET_EPOLLHUP;
    }
    mutexUnlock(&datagrams_lock);return ready;
}
