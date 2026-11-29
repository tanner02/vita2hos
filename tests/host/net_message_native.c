#define _GNU_SOURCE
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <sys/socket.h>
#include "net_horizon_message.h"
#include "net_horizon_cmsg.h"

typedef struct {unsigned device,refcount;void *fileStruct;} __handle;
static int native_fd=27,g_bsdErrno,mode,dispatches,translations;
static uint32_t g_bsdResult;
static bool old_system,allocation_failure,valid_handle=true;
static __handle handle={4,1,&native_fd};
static __handle *__get_handle(int fd){return fd==9 && valid_handle?&handle:NULL;}
static int FindDevice(const char *name){assert(!strcmp(name,"soc:"));return 4;}
static bool hosversionBefore(int major,int minor,int patch)
{assert(major==7 && !minor && !patch);return old_system;}
int _convert_errno(int error){assert(error==11);++translations;return EAGAIN;}
static void *test_memalign(size_t alignment,size_t size)
{
    if(allocation_failure)return NULL;
    void *pointer=NULL;assert(!posix_memalign(&pointer,alignment,size));return pointer;
}
/* Independent fixed wire records: version8; name16; one iovec; packed u64
 * length at offset25; control bytes; flags; result length. */
static const unsigned char send_request[71]={
    8,16,0,0,0, 16,2,0x12,0x34,127,0,0,1,0,0,0,0,0,0,0,0,
    1,0,0,0, 2,0,0,0,0,0,0,0, 'h','i', 24,0,0,0,
    20,0,0,0,0,0,0,0,7,0,0,0,0,0,0,0,127,0,0,1,0,0,0,0,
    0,0,0,0, 0,0,0,0
};
static const unsigned char receive_response[69]={
    8,16,0,0,0, 16,2,0x12,0x34,127,0,0,1,0,0,0,0,0,0,0,0,
    1,0,0,0, 4,0,0,0,0,0,0,0, 'd','a','t','a', 20,0,0,0,
    20,0,0,0,0,0,0,0,7,0,0,0,0,0,0,0,127,0,0,1,
    0,0,0,0, 4,0,0,0
};
static int mock_dispatch(int fd,void *buffer,size_t size,unsigned count,int flags,bool receiving)
{
    ++dispatches;assert(fd==27 && size==4096 && count==1 && (flags&MSG_DONTWAIT));
    assert(!((uintptr_t)buffer&4095));
    unsigned char *bytes=buffer;
    if(mode==1)return -1;
    if(mode==2)return 0;
    if(mode==3)return 2;
    if(mode==4){bytes[0]=7;return 1;}
    if(!receiving) {
        assert(!memcmp(bytes,send_request,sizeof(send_request)));
        for(unsigned i=sizeof(send_request);i<size;++i)assert(!bytes[i]);
        bytes[67]=2;return 1;
    }
    assert(bytes[0]==8 && v2h_hos_cmsg_u32(bytes+1)==16 && v2h_hos_cmsg_u32(bytes+21)==1);
    assert(v2h_hos_cmsg_u32(bytes+25)==8 && !v2h_hos_cmsg_u32(bytes+29));
    for(unsigned i=33;i<41;++i)assert(!bytes[i]);
    assert(v2h_hos_cmsg_u32(bytes+41)==128);
    for(unsigned i=45;i<size;++i)assert(!bytes[i]);
    memset(bytes,0,size);memcpy(bytes,receive_response,sizeof(receive_response));return 1;
}
static int bsdSendMMsg(int fd,void *buffer,size_t size,unsigned count,int flags)
{return mock_dispatch(fd,buffer,size,count,flags,false);}
static int bsdRecvMMsg(int fd,void *buffer,size_t size,unsigned count,int flags,struct timespec *timeout)
{
    assert(timeout);const unsigned char *bytes=(const unsigned char *)timeout;
    for(unsigned i=0;i<sizeof(*timeout);++i)assert(!bytes[i]);
    return mock_dispatch(fd,buffer,size,count,flags,true);
}
#define V2H_MESSAGE_NATIVE_TEST
#define memalign test_memalign
#include "../../source/net_message.c"
#undef memalign
static int err(unsigned n){return (int)(0x80410100u|n);}
int main(void)
{
    unsigned char name[16]={16,2,0x12,0x34,127,0,0,1},control[128]={0};
    const char data[]="hi";struct iovec vector={(void *)data,2};
    memcpy(control,send_request+39,24);
    struct msghdr message={0};message.msg_name=name;message.msg_namelen=16;message.msg_iov=&vector;message.msg_iovlen=1;
    message.msg_control=control;message.msg_controllen=24;
    void *workspace=NULL;
    assert(v2h_net_message_send(9,&message,&workspace)==2);void *original=workspace;
    assert(!memcmp(data,"hi",3) && !memcmp(control,send_request+39,24));
    unsigned char received[8]={0};vector=(struct iovec){received,sizeof(received)};
    message.msg_controllen=128;message.msg_namelen=16;
    assert(v2h_net_message_receive(9,&message,&workspace)==4 && workspace==original);
    assert(!memcmp(received,"data",4) && vector.iov_len==4 && message.msg_controllen==20 && message.msg_namelen==16);
    mode=1;g_bsdErrno=11;assert(v2h_net_message_receive(9,&message,&workspace)==err(35) && translations==1);
    g_bsdErrno=-1;g_bsdResult=0xd201;assert(v2h_net_message_receive(9,&message,&workspace)==err(23));
    g_bsdResult=0xd401;assert(v2h_net_message_receive(9,&message,&workspace)==err(14));
    g_bsdResult=0x10601;assert(v2h_net_message_receive(9,&message,&workspace)==err(16));
    g_bsdResult=1;assert(v2h_net_message_receive(9,&message,&workspace)==err(32));
    g_bsdErrno=0;assert(v2h_net_message_receive(9,&message,&workspace)==err(205));
    mode=2;assert(v2h_net_message_receive(9,&message,&workspace)==err(35));
    mode=3;assert(v2h_net_message_receive(9,&message,&workspace)==err(14));
    mode=4;assert(v2h_net_message_receive(9,&message,&workspace)==err(14));
    int previous=dispatches;valid_handle=false;assert(v2h_net_message_receive(9,&message,&workspace)==err(9));valid_handle=true;
    handle.device=5;assert(v2h_net_message_receive(9,&message,&workspace)==err(38));handle.device=4;
    old_system=true;assert(v2h_net_message_receive(9,&message,&workspace)==err(78));old_system=false;
    free(workspace);workspace=NULL;allocation_failure=true;
    assert(v2h_net_message_receive(9,&message,&workspace)==err(12) && !workspace);
    assert(dispatches==previous);
    puts("Native message descriptor mapping, exact IPC bytes, reuse, errors and zero-batch checks passed.");return 0;
}
