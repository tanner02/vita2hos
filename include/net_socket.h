#ifndef VITA2HOS_NET_SOCKET_H
#define VITA2HOS_NET_SOCKET_H
#include <stdbool.h>
#include <psp2/net/net.h>

/* Private guest descriptor namespace. No returned ID is an OS descriptor.
 * Calls return nonnegative results or encoded Vita network errors. They do
 * not modify guest TLS. Pointers are borrowed validated host mappings; a guest
 * export adapter must validate guest buffers and publish guest errno.
 * The SceNet export adapter performs those checks and uses guest TLS slot0x40. */
int v2h_net_start(void);
void v2h_net_stop(void);
bool v2h_net_active(void);
int v2h_net_socket(const char *name,int domain,int type,int protocol);
int v2h_net_close(int id);
int v2h_net_abort(int id,int flags);
int v2h_net_bind(int id,const SceNetSockaddrIn *address);
int v2h_net_connect(int id,const SceNetSockaddrIn *address);
int v2h_net_listen(int id,int backlog);
int v2h_net_accept(int id,SceNetSockaddrIn *address);
int v2h_net_name(int id,SceNetSockaddrIn *address,bool peer);
int v2h_net_send(int id,const void *data,unsigned size,int flags,const SceNetSockaddrIn *to);
int v2h_net_recv(int id,void *data,unsigned size,int flags,SceNetSockaddrIn *from);
int v2h_net_shutdown(int id,int how);
int v2h_net_set_option(int id,int level,int option,const void *value,unsigned size);
int v2h_net_get_option(int id,int level,int option,void *value,unsigned *size);
int v2h_net_epoll_create(const char *name,int flags);
int v2h_net_epoll_control(int id,int operation,int socket,const SceNetEpollEvent *event);
int v2h_net_epoll_wait(int id,SceNetEpollEvent *events,int capacity,int timeout_us);
int v2h_net_epoll_abort(int id,int flags);
int v2h_net_epoll_close(int id);
#endif
