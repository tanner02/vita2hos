#ifndef VITA2HOS_NET_DATAGRAM_H
#define VITA2HOS_NET_DATAGRAM_H
#include <stdint.h>
#include <psp2/net/net.h>
typedef struct V2hDatagram V2hDatagram;
typedef struct {int fd;void *endpoint;} V2hDatagramPoll;
/* Takes ownership of fd, including on allocation failure. Caller pins the
 * context across every operation; poll tokens separately pin native fds. */
V2hDatagram *v2h_datagram_create(int fd,int type,uint64_t generation);
void v2h_datagram_close(V2hDatagram *context);
void v2h_datagram_destroy(V2hDatagram *context);
int v2h_datagram_bind(V2hDatagram *context,const SceNetSockaddrIn *address);
int v2h_datagram_connect(V2hDatagram *context,const SceNetSockaddrIn *address);
int v2h_datagram_name(V2hDatagram *context,SceNetSockaddrIn *address,int peer);
int v2h_datagram_send(V2hDatagram *context,const void *data,unsigned size,const SceNetSockaddrIn *to);
int v2h_datagram_recv(V2hDatagram *context,void *data,unsigned size,int peek,SceNetSockaddrIn *from);
int v2h_datagram_shutdown(V2hDatagram *context,int how);
int v2h_datagram_set_option(V2hDatagram *context,int level,int option,int value);
int v2h_datagram_get_option(V2hDatagram *context,int level,int option,int *value);
V2hDatagramPoll v2h_datagram_poll_begin(V2hDatagram *context);
void v2h_datagram_poll_end(V2hDatagramPoll *token);
unsigned v2h_datagram_ready(V2hDatagram *context);
#endif
