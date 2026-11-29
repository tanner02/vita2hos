#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include "net_message.h"
#include "net_errno.h"

static int error_code(int n){return (int)(0x80410100u|(unsigned)n);}
#if defined(__SWITCH__) || defined(V2H_MESSAGE_NATIVE_TEST)
#ifndef V2H_MESSAGE_NATIVE_TEST
#include <switch.h>
#include <switch/services/bsd.h>
#include <malloc.h>
#include <sys/iosupport.h>
#endif
#include "net_horizon_message.h"

/* The SDK's errno translator is a linked global function; raw BSD-service
 * errno uses Nintendo/Linux numbering, not newlib or Vita numbering. */
extern int _convert_errno(int value);
enum {MESSAGE_WORKSPACE_SIZE=0x11000};
static int service_error(void)
{
    if(g_bsdErrno>0)return error_code(v2h_net_errno_from_native(_convert_errno(g_bsdErrno)));
    if(!g_bsdErrno)return error_code(205);
    switch(g_bsdResult) {
    case 0xd201:return error_code(23); /* Native descriptor table exhausted. */
    case 0xd401:return error_code(14);
    case 0x10601:return error_code(16);
    default:return error_code(32);
    }
}
static int native_message(int fd,struct msghdr *message,void **workspace,bool receiving)
{
    if(hosversionBefore(7,0,0))return error_code(78);
    __handle *handle=__get_handle(fd);int device=FindDevice("soc:");
    if(!handle)return error_code(9);
    if(device<0 || handle->device!=(unsigned)device || !handle->fileStruct)return error_code(38);
    int native_fd;memcpy(&native_fd,handle->fileStruct,sizeof(native_fd));
    if(native_fd<0)return error_code(9);
    if(!*workspace && !(*workspace=memalign(0x1000,MESSAGE_WORKSPACE_SIZE)))return error_code(12);
    int used=v2h_hos_message_encode(*workspace,MESSAGE_WORKSPACE_SIZE,message,!receiving);
    if(used<0)return used;
    size_t size=((unsigned)used+0xfffu)&~(size_t)0xfff;
    if(size>MESSAGE_WORKSPACE_SIZE)return error_code(40);
    memset((unsigned char *)*workspace+used,0,size-(unsigned)used);
    struct timespec timeout;memset(&timeout,0,sizeof(timeout));
    int result=receiving?bsdRecvMMsg(native_fd,*workspace,size,1,MSG_DONTWAIT,&timeout):
                         bsdSendMMsg(native_fd,*workspace,size,1,MSG_DONTWAIT);
    if(result<0)return service_error();
    /* A zero batch count is not a zero-byte UDP datagram (that has count1). */
    if(!result)return error_code(35);
    if(result!=1)return error_code(14);
    result=v2h_hos_message_decode(*workspace,size,message,receiving);
    return result==error_code(22)?error_code(14):result; /* Malformed service reply. */
}
int v2h_net_message_send(int fd,struct msghdr *message,void **workspace)
{return native_message(fd,message,workspace,false);}
int v2h_net_message_receive(int fd,struct msghdr *message,void **workspace)
{return native_message(fd,message,workspace,true);}
#else
int v2h_net_message_send(int fd,struct msghdr *message,void **workspace)
{
    (void)workspace;int result=(int)sendmsg(fd,message,0);
    return result<0?error_code(v2h_net_errno_from_native(errno)):result;
}
int v2h_net_message_receive(int fd,struct msghdr *message,void **workspace)
{
    (void)workspace;int result=(int)recvmsg(fd,message,0);
    return result<0?error_code(v2h_net_errno_from_native(errno)):result;
}
#endif
