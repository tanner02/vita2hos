/* Owned public-API networking probe. No game assets or external peers. */
#include <stdint.h>
#include <stddef.h>
#include <psp2/net/net.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#define REPORT "app0:/network-p2p-probe-v1.txt"
/* Freestanding aggregate initialization may emit a compiler memset call. */
void *memset(void *destination,int value,size_t size)
{
    volatile unsigned char *bytes=destination;
    for(size_t i=0;i<size;++i)bytes[i]=(unsigned char)value;
    return destination;
}
#define ATTEMPTS 200
static unsigned char net_memory[1024*1024] __attribute__((aligned(64)));
static const unsigned char payload[8]={0x00,0x76,0x32,0x68,0xff,0x4e,0x45,0x54};
static unsigned char received[32];
static int sockets[10]={-1,-1,-1,-1,-1,-1,-1,-1,-1,-1},epoll_id=-1,initialized;
static const char *close_tags[10]={"close_udp_rx","close_udp_tx","close_tcp_listener","close_tcp_client","close_tcp_peer","close_p2p_left","close_p2p_right","close_p2p_compact","close_p2p_reject","close_p2p_auto"};
static int *net_errno;
static unsigned failed,io_failed,passes,length;
static char line[192];
static void text(const char *s) {while(*s)line[length++]=*s++;}
static void hex(uint64_t value,unsigned digits)
{while(digits) {--digits;line[length++]="0123456789abcdef"[(value>>(digits*4))&15];}}
static int emit(int fresh)
{
    line[length++]='\n';
    int fd=sceIoOpen(REPORT,SCE_O_WRONLY|SCE_O_CREAT|(fresh?SCE_O_TRUNC:SCE_O_APPEND),0666);
    if(fd<0) {io_failed=1;return 0;}
    int written=sceIoWrite(fd,line,length),closed=sceIoClose(fd);
    if(written!=(int)length || closed<0) {io_failed=1;return 0;}
    return 1;
}
static int check(int okay,const char *tag,uint64_t value)
{
    int observed_errno=net_errno?*net_errno:0;
    length=0;text(okay?"PASS ":"FAIL ");text(tag);text(" value=");hex(value,16);
    text(" errno=");hex((uint32_t)observed_errno,8);
    if(okay)++passes;else failed=1;
    return emit(0) && okay;
}
static int same(const void *left,const void *right,unsigned size)
{const unsigned char *a=left,*b=right;for(unsigned i=0;i<size;++i)if(a[i]!=b[i])return 0;return 1;}
static int retry_delay(void)
{int r=sceKernelDelayThread(10000);return r==0 || check(0,"retry_delay",(uint32_t)r);}
static int encoded_error(int result,unsigned error)
{return (uint32_t)result==(UINT32_C(0x80410100)|error) && net_errno && *net_errno==(int)error;}
static int again(int result) {return encoded_error(result,SCE_NET_EAGAIN);}
static int nonblocking(int fd,const char *tag)
{int one=1,r=sceNetSetsockopt(fd,SCE_NET_SOL_SOCKET,SCE_NET_SO_NBIO,&one,sizeof(one));return check(r==0,tag,(uint32_t)r);}
static void loopback(SceNetSockaddrIn *address)
{
    unsigned char *p=(unsigned char *)address;for(unsigned i=0;i<sizeof(*address);++i)p[i]=0;
    address->sin_len=sizeof(*address);address->sin_family=SCE_NET_AF_INET;
    address->sin_addr.s_addr=sceNetHtonl(SCE_NET_INADDR_LOOPBACK);
}
static int bind_ephemeral(int fd,SceNetSockaddrIn *bound,const char *tag)
{
    loopback(bound);
    int r=sceNetBind(fd,(SceNetSockaddr *)bound,sizeof(*bound));
    if(r!=0)return check(0,tag,(uint32_t)r);
    unsigned size=sizeof(*bound);r=sceNetGetsockname(fd,(SceNetSockaddr *)bound,&size);
    return check(r==0 && size==sizeof(*bound) && bound->sin_family==SCE_NET_AF_INET &&
        bound->sin_port!=0 && bound->sin_addr.s_addr==sceNetHtonl(SCE_NET_INADDR_LOOPBACK),tag,(uint32_t)r);
}
static int send_datagram(int fd,const SceNetSockaddrIn *to)
{
    for(unsigned i=0;i<ATTEMPTS;++i) {
        int r=sceNetSendto(fd,payload,sizeof(payload),0,(const SceNetSockaddr *)to,sizeof(*to));
        if(!again(r))return r;
        if(!retry_delay())return -1;
    }
    check(0,"udp_send_bound",ATTEMPTS);return -1;
}
static int recv_datagram(int fd,SceNetSockaddrIn *from,unsigned *size)
{
    for(unsigned i=0;i<ATTEMPTS;++i) {
        *size=sizeof(*from);
        int r=sceNetRecvfrom(fd,received,sizeof(received),0,(SceNetSockaddr *)from,size);
        if(!again(r))return r;
        if(!retry_delay())return -1;
    }
    check(0,"udp_recv_bound",ATTEMPTS);return -1;
}
static int wait_ready(SceNetEpollEvent *event)
{
    for(unsigned i=0;i<ATTEMPTS;++i) {
        int r=sceNetEpollWait(epoll_id,event,1,0);
        if(r!=0)return r;
        if(!retry_delay())return -1;
    }
    check(0,"epoll_bound",ATTEMPTS);return -1;
}
static int accept_bounded(int listener)
{
    for(unsigned i=0;i<ATTEMPTS;++i) {
        SceNetSockaddrIn peer;unsigned size=sizeof(peer);
        int r=sceNetAccept(listener,(SceNetSockaddr *)&peer,&size);
        if(!again(r))return r;
        if(!retry_delay())return -1;
    }
    check(0,"accept_bound",ATTEMPTS);return -1;
}
static int transfer(int fd,int sending)
{
    unsigned done=0;
    for(unsigned i=0;i<ATTEMPTS && done<sizeof(payload);++i) {
        int r=sending?sceNetSend(fd,payload+done,sizeof(payload)-done,0):
            sceNetRecv(fd,received+done,sizeof(payload)-done,0);
        if(r>0 && (unsigned)r<=sizeof(payload)-done) {done+=(unsigned)r;continue;}
        if(!again(r))return r;
        if(!retry_delay())return -1;
    }
    if(done==sizeof(payload))return (int)done;
    check(0,"tcp_transfer_bound",done);return -1;
}
/* Literal independent wire peers, not the implementation's P2P encoder. */
static const unsigned char wire_left[14]={0xff,0x83,0x12,0x34,0x11,0x11,0,0x76,0x32,0x68,0xff,0x4e,0x45,0x54};
static const unsigned char wire_right[14]={0xff,0x83,0x12,0x34,0x22,0x22,0,0x76,0x32,0x68,0xff,0x4e,0x45,0x54};
static const unsigned char wire_unknown[14]={0xff,0x83,0x12,0x34,0x33,0x33,0,0x76,0x32,0x68,0xff,0x4e,0x45,0x54};
static const unsigned char wire_sent_wide[14]={0xff,0x83,0x11,0x11,0x33,0x33,0,0x76,0x32,0x68,0xff,0x4e,0x45,0x54};
static const unsigned char wire_sent_compact[12]={0xff,0xc3,0x12,0x11,0,0x76,0x32,0x68,0xff,0x4e,0x45,0x54};
static int send_wire(const SceNetSockaddrIn *to,const void *bytes,unsigned size)
{
    for(unsigned i=0;i<ATTEMPTS;++i) {
        int r=sceNetSendto(sockets[1],bytes,size,0,(const SceNetSockaddr *)to,sizeof(*to));
        if(!again(r))return r;
        if(!retry_delay())return -1;
    }
    check(0,"wire_send_bound",ATTEMPTS);return -1;
}
static int wait_pair(SceNetEpollEvent events[2])
{
    for(unsigned i=0;i<ATTEMPTS;++i) {
        int r=sceNetEpollWait(epoll_id,events,2,0);
        if(r!=0)return r;
        if(!retry_delay())return -1;
    }
    check(0,"pair_epoll_bound",ATTEMPTS);return -1;
}
static int bind_p2p(int fd,const SceNetSockaddrIn *physical,int wildcard,unsigned vport,const char *tag)
{
    SceNetSockaddrIn a=*physical;if(wildcard)a.sin_addr.s_addr=0;a.sin_vport=sceNetHtons((uint16_t)vport);
    int r=sceNetBind(fd,(SceNetSockaddr *)&a,sizeof(a));if(r)return check(0,tag,(uint32_t)r);
    SceNetSockaddrIn actual;unsigned size=sizeof(actual);r=sceNetGetsockname(fd,(SceNetSockaddr *)&actual,&size);
    return check(r==0 && size==sizeof(actual) && actual.sin_port==a.sin_port && actual.sin_addr.s_addr==a.sin_addr.s_addr && actual.sin_vport==a.sin_vport,tag,(uint32_t)r);
}
static int p2p_source(const SceNetSockaddrIn *from,unsigned size,const SceNetSockaddrIn *peer)
{return size==sizeof(*from) && from->sin_family==SCE_NET_AF_INET && from->sin_port==peer->sin_port && from->sin_addr.s_addr==peer->sin_addr.s_addr && sceNetNtohs(from->sin_vport)==0x1234;}
#define REQUIRE(okay,tag,value) do {if(!check((okay),(tag),(uint32_t)(value)))goto cleanup;} while(0)
int module_start(SceSize args,void *argp)
{
    (void)args;(void)argp;
    length=0;text("network-p2p-probe-v1");if(!emit(1))goto cleanup;
    SceNetInitParam init={net_memory,sizeof(net_memory),0};
    int r=sceNetInit(&init);initialized=r==0;REQUIRE(r==0,"init",r);
    net_errno=sceNetErrnoLoc();REQUIRE(net_errno!=0,"errno_location",0);
    length=0;text("WAIT udp");if(!emit(0))goto cleanup;
    SceNetSockaddrIn udp_rx,udp_tx,from;unsigned from_size;
    sockets[0]=sceNetSocket("owned_udp_rx",SCE_NET_AF_INET,SCE_NET_SOCK_DGRAM,0);
    REQUIRE(sockets[0]>=0,"udp_rx_socket",sockets[0]);
    sockets[1]=sceNetSocket("owned_udp_tx",SCE_NET_AF_INET,SCE_NET_SOCK_DGRAM,0);
    REQUIRE(sockets[1]>=0,"udp_tx_socket",sockets[1]);
    if(!nonblocking(sockets[0],"udp_rx_nbio") || !nonblocking(sockets[1],"udp_tx_nbio") ||
       !bind_ephemeral(sockets[0],&udp_rx,"udp_rx_bind_name") ||
       !bind_ephemeral(sockets[1],&udp_tx,"udp_tx_bind_name"))goto cleanup;
    *net_errno=0;r=sceNetRecv(sockets[0],received,sizeof(received),0);int empty_errno=*net_errno;
    REQUIRE((uint32_t)r==UINT32_C(0x80410123),"nbio_empty_return",r);
    REQUIRE(empty_errno==35,"nbio_positive_errno",empty_errno);
    epoll_id=sceNetEpollCreate("owned_epoll",0);REQUIRE(epoll_id>=0,"epoll_create",epoll_id);
    SceNetEpollEvent registration={0},event={0};
    registration.events=SCE_NET_EPOLLIN;registration.data.u64=UINT64_C(0xfedcba9876543210);
    r=sceNetEpollControl(epoll_id,SCE_NET_EPOLL_CTL_ADD,sockets[0],&registration);REQUIRE(r==0,"epoll_add",r);
    r=sceNetEpollWait(epoll_id,&event,1,0);REQUIRE(r==0,"epoll_empty_zero_timeout",r);
    r=send_datagram(sockets[1],&udp_rx);REQUIRE(r==(int)sizeof(payload),"udp_send",r);
    r=wait_ready(&event);REQUIRE(r==1 && (event.events&SCE_NET_EPOLLIN),"epoll_ready",r);
    if(!check(event.data.u64==registration.data.u64,"epoll_full_u64",event.data.u64))goto cleanup;
    r=recv_datagram(sockets[0],&from,&from_size);
    REQUIRE(r==(int)sizeof(payload) && same(received,payload,sizeof(payload)),"udp_payload",r);
    REQUIRE(from_size==sizeof(from) && from.sin_family==SCE_NET_AF_INET &&
        from.sin_port==udp_tx.sin_port && from.sin_addr.s_addr==udp_tx.sin_addr.s_addr,"udp_source",from_size);
    r=sceNetEpollControl(epoll_id,SCE_NET_EPOLL_CTL_DEL,sockets[0],&registration);REQUIRE(r==0,"epoll_del",r);
    r=send_datagram(sockets[1],&udp_rx);REQUIRE(r==(int)sizeof(payload),"udp_send_after_del",r);
    r=sceNetEpollWait(epoll_id,&event,1,0);REQUIRE(r==0,"epoll_del_suppresses",r);
    r=recv_datagram(sockets[0],&from,&from_size);
    REQUIRE(r==(int)sizeof(payload) && same(received,payload,sizeof(payload)),"udp_drain_after_del",r);
    r=sceNetEpollDestroy(epoll_id);if(r==0)epoll_id=-1;REQUIRE(r==0,"epoll_destroy",r);
    length=0;text("WAIT tcp");if(!emit(0))goto cleanup;
    SceNetSockaddrIn listener;
    sockets[2]=sceNetSocket("owned_tcp_listener",SCE_NET_AF_INET,SCE_NET_SOCK_STREAM,0);
    REQUIRE(sockets[2]>=0,"tcp_listener_socket",sockets[2]);
    sockets[3]=sceNetSocket("owned_tcp_client",SCE_NET_AF_INET,SCE_NET_SOCK_STREAM,0);
    REQUIRE(sockets[3]>=0,"tcp_client_socket",sockets[3]);
    if(!nonblocking(sockets[2],"tcp_listener_nbio") || !nonblocking(sockets[3],"tcp_client_nbio") ||
       !bind_ephemeral(sockets[2],&listener,"tcp_listener_bind_name"))goto cleanup;
    r=sceNetListen(sockets[2],1);REQUIRE(r==0,"tcp_listen",r);
    r=sceNetConnect(sockets[3],(SceNetSockaddr *)&listener,sizeof(listener));
    REQUIRE(r==0 || encoded_error(r,SCE_NET_EINPROGRESS),"tcp_connect_started",r);
    sockets[4]=accept_bounded(sockets[2]);REQUIRE(sockets[4]>=0,"tcp_accept",sockets[4]);
    if(!nonblocking(sockets[4],"tcp_peer_nbio"))goto cleanup;
    int socket_error=-1;unsigned option_size=sizeof(socket_error);
    r=sceNetGetsockopt(sockets[3],SCE_NET_SOL_SOCKET,SCE_NET_SO_ERROR,&socket_error,&option_size);
    REQUIRE(r==0 && option_size==sizeof(socket_error) && socket_error==0,"tcp_connected_so_error",socket_error);
    r=transfer(sockets[3],1);REQUIRE(r==(int)sizeof(payload),"tcp_send",r);
    r=transfer(sockets[4],0);REQUIRE(r==(int)sizeof(payload) && same(received,payload,sizeof(payload)),"tcp_payload",r);
    r=transfer(sockets[4],1);REQUIRE(r==(int)sizeof(payload),"tcp_echo_send",r);
    r=transfer(sockets[3],0);REQUIRE(r==(int)sizeof(payload) && same(received,payload,sizeof(payload)),"tcp_echo_payload",r);
    length=0;text("WAIT p2p");if(!emit(0))goto cleanup;
    const char *p2p_names[5]={"owned_p2p_left","owned_p2p_right","owned_p2p_compact","owned_p2p_reject","owned_p2p_auto"};
    const char *p2p_tags[5]={"p2p_left_socket","p2p_right_socket","p2p_compact_socket","p2p_reject_socket","p2p_auto_socket"};
    for(unsigned i=0;i<5;++i) {
        sockets[i+5]=sceNetSocket(p2p_names[i],SCE_NET_AF_INET,SCE_NET_SOCK_DGRAM_P2P,0);
        if(!check(sockets[i+5]>=0,p2p_tags[i],(uint32_t)sockets[i+5]))goto cleanup;
    }
    if(!nonblocking(sockets[5],"p2p_left_nbio") || !nonblocking(sockets[6],"p2p_right_nbio") || !nonblocking(sockets[7],"p2p_compact_nbio"))goto cleanup;
    SceNetSockaddrIn p2p_address=udp_rx;p2p_address.sin_port=0;p2p_address.sin_vport=sceNetHtons(0x1111);
    r=sceNetBind(sockets[8],(SceNetSockaddr *)&p2p_address,sizeof(p2p_address));REQUIRE(encoded_error(r,22),"p2p_zero_physical_rejected",r);
    p2p_address=udp_rx;p2p_address.sin_vport=sceNetHtons(0x8000);
    r=sceNetBind(sockets[8],(SceNetSockaddr *)&p2p_address,sizeof(p2p_address));REQUIRE(encoded_error(r,13),"p2p_reserved_vport_rejected",r);
    if(!bind_p2p(sockets[5],&udp_rx,1,0x1111,"p2p_left_bind_name") || !bind_p2p(sockets[6],&udp_rx,0,0x2222,"p2p_right_bind_name") || !bind_p2p(sockets[7],&udp_rx,0,18,"p2p_compact_bind_name"))goto cleanup;
    p2p_address=udp_rx;p2p_address.sin_addr.s_addr=0;p2p_address.sin_vport=sceNetHtons(0x1111);
    r=sceNetBind(sockets[8],(SceNetSockaddr *)&p2p_address,sizeof(p2p_address));REQUIRE(encoded_error(r,48),"p2p_duplicate_vport_rejected",r);
    r=sceNetSocketClose(sockets[8]);if(r==0)sockets[8]=-1;REQUIRE(r==0,"close_p2p_reject",r);
    p2p_address=udp_rx;p2p_address.sin_addr.s_addr=0;p2p_address.sin_vport=0;
    r=sceNetBind(sockets[9],(SceNetSockaddr *)&p2p_address,sizeof(p2p_address));REQUIRE(r==0,"p2p_auto_bind",r);
    from_size=sizeof(from);r=sceNetGetsockname(sockets[9],(SceNetSockaddr *)&from,&from_size);
    unsigned automatic=sceNetNtohs(from.sin_vport);
    REQUIRE(r==0 && from_size==sizeof(from) && from.sin_port==udp_rx.sin_port && automatic>=32768 && automatic<=39999,"p2p_auto_vport_range",automatic);
    r=sceNetSocketClose(sockets[9]);if(r==0)sockets[9]=-1;REQUIRE(r==0,"close_p2p_auto",r);
    epoll_id=sceNetEpollCreate("owned_p2p_epoll",0);REQUIRE(epoll_id>=0,"p2p_epoll_create",epoll_id);
    SceNetEpollEvent pair[2]={{0},{0}},left_event={0},right_event={0};
    left_event.events=right_event.events=SCE_NET_EPOLLIN;
    left_event.data.u64=UINT64_C(0x8877665544332211);right_event.data.u64=UINT64_C(0x1122334455667788);
    r=sceNetEpollControl(epoll_id,SCE_NET_EPOLL_CTL_ADD,sockets[5],&left_event);REQUIRE(r==0,"p2p_epoll_add_left",r);
    r=sceNetEpollControl(epoll_id,SCE_NET_EPOLL_CTL_ADD,sockets[6],&right_event);REQUIRE(r==0,"p2p_epoll_add_right",r);
    r=send_wire(&udp_rx,wire_left,sizeof(wire_left));REQUIRE(r==14,"p2p_wire_to_left",r);
    r=wait_pair(pair);if(!check(r==1 && (pair[0].events&SCE_NET_EPOLLIN) && pair[0].data.u64==left_event.data.u64,"p2p_epoll_only_left_u64",pair[0].data.u64))goto cleanup;
    r=sceNetRecv(sockets[6],received,sizeof(received),0);REQUIRE(encoded_error(r,35),"p2p_right_empty",r);
    r=recv_datagram(sockets[5],&from,&from_size);REQUIRE(r==8 && same(received,payload,8),"p2p_left_payload",r);
    REQUIRE(p2p_source(&from,from_size,&udp_tx),"p2p_left_source",sceNetNtohs(from.sin_vport));
    r=send_wire(&udp_rx,wire_right,sizeof(wire_right));REQUIRE(r==14,"p2p_wire_to_right",r);
    r=wait_pair(pair);if(!check(r==1 && (pair[0].events&SCE_NET_EPOLLIN) && pair[0].data.u64==right_event.data.u64,"p2p_epoll_only_right_u64",pair[0].data.u64))goto cleanup;
    r=recv_datagram(sockets[6],&from,&from_size);REQUIRE(r==8 && same(received,payload,8),"p2p_right_payload",r);
    REQUIRE(p2p_source(&from,from_size,&udp_tx),"p2p_right_source",sceNetNtohs(from.sin_vport));
    p2p_address=udp_tx;p2p_address.sin_vport=sceNetHtons(0x3333);
    r=send_datagram(sockets[5],&p2p_address);REQUIRE(r==8,"p2p_wide_send",r);
    r=recv_datagram(sockets[1],&from,&from_size);REQUIRE(r==14 && same(received,wire_sent_wide,14),"p2p_wide_wire_bytes",r);
    p2p_address.sin_vport=sceNetHtons(17);r=send_datagram(sockets[7],&p2p_address);REQUIRE(r==8,"p2p_compact_send",r);
    r=recv_datagram(sockets[1],&from,&from_size);REQUIRE(r==12 && same(received,wire_sent_compact,12),"p2p_compact_wire_bytes",r);
    r=send_wire(&udp_rx,wire_unknown,sizeof(wire_unknown));REQUIRE(r==14,"p2p_unknown_send",r);
    r=recv_datagram(sockets[0],&from,&from_size);REQUIRE(r==14 && same(received,wire_unknown,14),"p2p_unknown_raw_udp",r);
    r=send_datagram(sockets[1],&udp_rx);REQUIRE(r==8,"p2p_plain_udp_send",r);
    r=recv_datagram(sockets[0],&from,&from_size);REQUIRE(r==8 && same(received,payload,8),"p2p_plain_udp_payload",r);
    r=sceNetSocketClose(sockets[5]);if(r==0)sockets[5]=-1;REQUIRE(r==0,"close_p2p_left",r);
    r=send_wire(&udp_rx,wire_right,sizeof(wire_right));REQUIRE(r==14,"p2p_right_after_left_close_send",r);
    r=wait_pair(pair);if(!check(r==1 && (pair[0].events&SCE_NET_EPOLLIN) && pair[0].data.u64==right_event.data.u64,"p2p_right_after_left_close_ready",pair[0].data.u64))goto cleanup;
    r=recv_datagram(sockets[6],&from,&from_size);REQUIRE(r==8 && same(received,payload,8) && p2p_source(&from,from_size,&udp_tx),"p2p_right_after_left_close_payload",r);
    r=sceNetEpollDestroy(epoll_id);if(r==0)epoll_id=-1;REQUIRE(r==0,"p2p_epoll_destroy",r);
cleanup:
    if(epoll_id>=0) {int result=sceNetEpollDestroy(epoll_id);check(result==0,"cleanup_epoll",(uint32_t)result);}
    for(unsigned i=0;i<10;++i)if(sockets[i]>=0) {
        int result=sceNetSocketClose(sockets[i]);check(result==0,close_tags[i],(uint32_t)result);
    }
    if(initialized) {int result=sceNetTerm();check(result==0,"term",(uint32_t)result);}
    if(!failed && !io_failed)check(1,"complete",passes+1);
    int status=(failed || io_failed)?1:0;sceKernelExitProcess(status);return status;
}
