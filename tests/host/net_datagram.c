#define _GNU_SOURCE
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "net_socket.h"

static int err(unsigned n){return (int)(0x80410100u|n);}
static SceNetSockaddrIn address(unsigned port,unsigned virtual_port,unsigned ip)
{
    SceNetSockaddrIn a={0};a.sin_len=16;a.sin_family=2;a.sin_addr.s_addr=htonl(ip);
    a.sin_port=htons((uint16_t)port);a.sin_vport=htons((uint16_t)virtual_port);return a;
}
static int guest(int type)
{
    int id=v2h_net_socket("routing-test",2,type,0);assert(id>=0);return id;
}
static int peer(struct sockaddr_in *bound)
{
    int fd=socket(AF_INET,SOCK_DGRAM,0);assert(fd>=0);
    struct timeval timeout={.tv_sec=1};assert(!setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout)));
    *bound=(struct sockaddr_in){.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    assert(!bind(fd,(struct sockaddr *)bound,sizeof(*bound)));socklen_t size=sizeof(*bound);
    assert(!getsockname(fd,(struct sockaddr *)bound,&size));return fd;
}
static void send_wire(int fd,unsigned port,const void *data,unsigned size)
{
    struct sockaddr_in to={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK),.sin_port=htons((uint16_t)port)};
    assert(sendto(fd,data,size,0,(struct sockaddr *)&to,sizeof(to))==(int)size);
}
static void expect_packet(int id,const void *expected,unsigned size,unsigned source_port,unsigned virtual_port)
{
    unsigned char data[128];SceNetSockaddrIn from;
    int ep=v2h_net_epoll_create("receive",0);assert(ep>=0);
    SceNetEpollEvent event={.events=1,.data.u64=0x123456789abcdef0ull},output;
    assert(!v2h_net_epoll_control(ep,1,id,&event));
    assert(v2h_net_epoll_wait(ep,&output,1,200000)==1 && output.data.u64==event.data.u64);
    assert(v2h_net_recv(id,data,sizeof(data),0x80,&from)==(int)size);
    assert(!memcmp(data,expected,size));
    assert(from.sin_addr.s_addr==htonl(INADDR_LOOPBACK) && ntohs(from.sin_port)==source_port && ntohs(from.sin_vport)==virtual_port);
    assert(!v2h_net_epoll_close(ep));
}
int main(void)
{
    assert(!v2h_net_start());
    int ordinary=guest(2);SceNetSockaddrIn a=address(0,0,INADDR_LOOPBACK);
    assert(!v2h_net_bind(ordinary,&a));assert(!v2h_net_name(ordinary,&a,false));unsigned port=ntohs(a.sin_port);
    int left=guest(6),right=guest(6),compact=guest(6);
    SceNetSockaddrIn l=address(port,0x1111,INADDR_ANY),r=address(port,0x2222,INADDR_LOOPBACK),c=address(port,18,INADDR_ANY);
    assert(v2h_net_connect(left,&r)==err(49));assert(v2h_net_send(left,"x",1,0,&r)==err(49));
    assert(v2h_net_listen(left,1)==err(45));
    assert(!v2h_net_bind(left,&l));assert(!v2h_net_bind(right,&r));assert(!v2h_net_bind(compact,&c));
    int duplicate=guest(6);assert(v2h_net_bind(duplicate,&l)==err(48));assert(!v2h_net_close(duplicate));
    int denied=guest(6);SceNetSockaddrIn reserved=address(port,0x8000,INADDR_ANY);
    assert(v2h_net_bind(denied,&reserved)==err(13));assert(!v2h_net_close(denied));
    int automatic=guest(6);SceNetSockaddrIn automatic_address=address(port,0,INADDR_ANY);
    assert(!v2h_net_bind(automatic,&automatic_address));assert(!v2h_net_name(automatic,&automatic_address,false));
    assert(ntohs(automatic_address.sin_vport)>=32768 && ntohs(automatic_address.sin_vport)<=39999);
    assert(!v2h_net_close(automatic));
    struct sockaddr_in remote;int fd=peer(&remote);unsigned peer_port=ntohs(remote.sin_port);
    const unsigned char wide[]={0xff,0x83,0x12,0x34,0x11,0x11,0x00,0xff,0x42};
    send_wire(fd,port,wide,sizeof(wide));expect_packet(left,"\x00\xff\x42",3,peer_port,0x1234);
    char scratch[128];assert(v2h_net_recv(right,scratch,sizeof(scratch),0x80,NULL)==err(35));
    assert(v2h_net_recv(ordinary,scratch,sizeof(scratch),0x80,NULL)==err(35));
    const unsigned char to_right[]={0xff,0x83,0x12,0x34,0x22,0x22,'r'};
    send_wire(fd,port,to_right,sizeof(to_right));expect_packet(right,"r",1,peer_port,0x1234);
    const unsigned char short_frame[]={0xff,0xc3,17,18,'c'};
    send_wire(fd,port,short_frame,sizeof(short_frame));expect_packet(compact,"c",1,peer_port,17);
    const unsigned char explicit_length[]={0xff,0x43,0,3,17,18,'e',0xee};
    send_wire(fd,port,explicit_length,sizeof(explicit_length));expect_packet(compact,"e",1,peer_port,17);
    const unsigned char unknown[]={0xff,0x83,0x12,0x34,0x33,0x33,'u'};
    send_wire(fd,port,unknown,sizeof(unknown));expect_packet(ordinary,unknown,sizeof(unknown),peer_port,0);
    send_wire(fd,port,"plain",5);expect_packet(ordinary,"plain",5,peer_port,0);
    SceNetSockaddrIn destination=address(peer_port,0x4321,INADDR_LOOPBACK);
    assert(v2h_net_send(right,"wire",4,0,&destination)==4);
    struct sockaddr_in source;socklen_t source_size=sizeof(source);
    int size=(int)recvfrom(fd,scratch,sizeof(scratch),0,(struct sockaddr *)&source,&source_size);
    const unsigned char expected[]={0xff,0x83,0x22,0x22,0x43,0x21,'w','i','r','e'};
    assert(size==sizeof(expected) && !memcmp(scratch,expected,sizeof(expected)) && ntohs(source.sin_port)==port);
    destination.sin_vport=htons(17);assert(v2h_net_send(compact,"s",1,0,&destination)==1);
    size=(int)recvfrom(fd,scratch,sizeof(scratch),0,NULL,NULL);
    const unsigned char expected_short[]={0xff,0xc3,18,17,'s'};
    assert(size==sizeof(expected_short) && !memcmp(scratch,expected_short,sizeof(expected_short)));
    assert(v2h_net_send(right,"x",65502,0,&destination)==err(40));
    int ep=v2h_net_epoll_create("two-ports",0);assert(ep>=0);
    SceNetEpollEvent e={.events=1,.data.u64=10},out[2];assert(!v2h_net_epoll_control(ep,1,left,&e));
    e.data.u64=11;assert(!v2h_net_epoll_control(ep,1,right,&e));
    send_wire(fd,port,wide,sizeof(wide));assert(v2h_net_epoll_wait(ep,out,2,200000)==1 && out[0].data.u64==10);
    assert(v2h_net_recv(left,scratch,1,2,NULL)==1 && (unsigned char)scratch[0]==0);
    assert(v2h_net_recv(left,scratch,sizeof(scratch),0,NULL)==3);
    assert(!v2h_net_close(left)); /* Sharing peer and its physical port survive. */
    send_wire(fd,port,to_right,sizeof(to_right));expect_packet(right,"r",1,peer_port,0x1234);
    destination.sin_vport=htons(0x3333);assert(!v2h_net_connect(right,&destination));
    SceNetSockaddrIn connected;assert(!v2h_net_name(right,&connected,true) && connected.sin_vport==destination.sin_vport);
    send_wire(fd,port,to_right,sizeof(to_right));expect_packet(ordinary,to_right,sizeof(to_right),peer_port,0);
    const unsigned char connected_frame[]={0xff,0x83,0x33,0x33,0x22,0x22,'p'};
    send_wire(fd,port,connected_frame,sizeof(connected_frame));expect_packet(right,"p",1,peer_port,0x3333);
    assert(v2h_net_send(right,"z",1,0,NULL)==1);size=(int)recvfrom(fd,scratch,sizeof(scratch),0,NULL,NULL);
    const unsigned char connected_wire[]={0xff,0x83,0x22,0x22,0x33,0x33,'z'};
    assert(size==sizeof(connected_wire) && !memcmp(scratch,connected_wire,sizeof(connected_wire)));
    int before=0;unsigned option_size=4;assert(!v2h_net_get_option(right,0xffff,0x1002,&before,&option_size));
    int tiny=512;assert(!v2h_net_set_option(compact,0xffff,0x1002,&tiny,4));
    int after=0;option_size=4;assert(!v2h_net_get_option(right,0xffff,0x1002,&after,&option_size) && after==before);
    assert(!v2h_net_shutdown(right,2));SceNetSockaddrIn eof;memset(&eof,0xa5,sizeof(eof));
    assert(v2h_net_recv(right,scratch,1,0,&eof)==0 && !eof.sin_port && !eof.sin_vport);
    assert(!v2h_net_close(right));assert(!v2h_net_close(compact));assert(!v2h_net_close(ordinary));assert(!v2h_net_epoll_close(ep));
    assert(!close(fd));v2h_net_stop();
    puts("Shared UDP/P2P physical ports, independent virtual routing, wire bytes, peers and readiness checks passed.");return 0;
}
