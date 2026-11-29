#ifndef VITA2HOS_NET_MESSAGE_H
#define VITA2HOS_NET_MESSAGE_H
#include <sys/socket.h>
/* Private nonblocking native datagram I/O. Returns byte counts or encoded Vita
 * errors. Caller pins the owned native fd and serializes reuse of workspace;
 * free(*workspace) when its endpoint is destroyed. */
int v2h_net_message_send(int fd,struct msghdr *message,void **workspace);
int v2h_net_message_receive(int fd,struct msghdr *message,void **workspace);
#endif
