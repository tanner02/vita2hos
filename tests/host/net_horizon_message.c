/* Literal Horizon message wire oracles; host execution is not native proof. */
#include "net_horizon_message.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <sys/uio.h>

static int err(unsigned n) {return (int)(UINT32_C(0x80410100)|n);}
/* Name16 makes the eight-byte iov length start at packed byte offset25. */
static const unsigned char literal[]={
    8,16,0,0,0,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,
    1,0,0,0,1,0,0,0,0,0,0,0,0xa5,0,0,0,0,0,0,0,0,1,0,0,0
};
static void put32(unsigned char *p,uint32_t value)
{for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(value>>(8*i));}
static void put64(unsigned char *p,uint64_t value)
{for(unsigned i=0;i<8;++i)p[i]=(unsigned char)(value>>(8*i));}
static struct msghdr one(unsigned char *name,unsigned char *data,struct iovec *iov)
{
    *iov=(struct iovec){data,1};
    return (struct msghdr){.msg_name=name,.msg_namelen=16,.msg_iov=iov,.msg_iovlen=1};
}
static void literal_and_unaligned(void)
{
    assert(sizeof(literal)==46 && literal[25]==1 && literal[33]==0xa5);
    for(unsigned displacement=1;displacement<=7;++displacement) {
        unsigned char storage[64],name[16],data[1],before_name[16];struct iovec iov;
        for(unsigned i=0;i<16;++i)name[i]=(unsigned char)i;
        data[0]=0xa5;memcpy(before_name,name,16);memset(storage,0xcc,sizeof(storage));
        struct msghdr message=one(name,data,&iov);
        int used=v2h_hos_message_encode(storage+displacement,sizeof(storage)-displacement,&message,true);
        assert(used==46 && !memcmp(storage+displacement,literal,42));
        assert(!memcmp(storage+displacement+42,"\0\0\0\0",4));
        assert(!memcmp(name,before_name,16) && data[0]==0xa5 && iov.iov_len==1);
        for(unsigned i=0;i<displacement;++i)assert(storage[i]==0xcc);
        assert(storage[displacement+46]==0xcc);
        memcpy(storage+displacement,literal,sizeof(literal));memset(name,0xee,16);data[0]=0xee;
        assert(v2h_hos_message_decode(storage+displacement,sizeof(literal),&message,true)==1);
        assert(!memcmp(name,before_name,16) && data[0]==0xa5 && message.msg_namelen==16 && iov.iov_len==1);
        assert(message.msg_name==name && message.msg_iov==&iov && !message.msg_flags);
        assert(!memcmp(storage+displacement,literal,sizeof(literal)));
    }
}
static void reserve_and_send_decode(void)
{
    unsigned char name[20],data[4],control[3],wire[128];struct iovec iov={data,4};
    memset(name,0x11,sizeof(name));memset(data,0x22,sizeof(data));memset(control,0x33,sizeof(control));
    struct msghdr message={.msg_name=name,.msg_namelen=20,.msg_iov=&iov,.msg_iovlen=1,
                          .msg_control=control,.msg_controllen=3};
    assert(v2h_hos_message_encode(wire,sizeof(wire),&message,false)==56);
    for(unsigned i=5;i<25;++i)assert(!wire[i]); /* reserved name */
    for(unsigned i=37;i<41;++i)assert(!wire[i]); /* reserved data */
    for(unsigned i=45;i<48;++i)assert(!wire[i]); /* reserved control */
    assert(v2h_hos_message_decode(literal,sizeof(literal),&message,false)==1);
    for(unsigned i=0;i<sizeof(name);++i)assert(name[i]==0x11);
    for(unsigned i=0;i<sizeof(data);++i)assert(data[i]==0x22);
    for(unsigned i=0;i<sizeof(control);++i)assert(control[i]==0x33);
    assert(message.msg_namelen==16 && message.msg_controllen==0 && iov.iov_len==1);
}
static void two_iov_and_empty(void)
{
    unsigned char header[]={0xff,0x83,0x11,0x11,0x33,0x33};
    unsigned char payload[]={0,0x76,0x32,0x68,0xff,0x4e,0x45,0x54},wire[80];
    static const unsigned char expected[]={8,0,0,0,0,2,0,0,0,
        6,0,0,0,0,0,0,0,0xff,0x83,0x11,0x11,0x33,0x33,
        8,0,0,0,0,0,0,0,0,0x76,0x32,0x68,0xff,0x4e,0x45,0x54,
        0,0,0,0,0,0,0,0,0,0,0,0};
    struct iovec iov[2]={{header,sizeof(header)},{payload,sizeof(payload)}};
    struct msghdr message={.msg_iov=iov,.msg_iovlen=2};
    assert(v2h_hos_message_encode(wire,sizeof(wire),&message,true)==51);
    assert(sizeof(expected)==51 && !memcmp(wire,expected,51));
    put32(wire+47,14);
    unsigned char first[10],second[10];memset(first,0xcc,10);memset(second,0xdd,10);
    struct iovec output[2]={{first,10},{second,10}};
    struct msghdr received={.msg_iov=output,.msg_iovlen=2};
    assert(v2h_hos_message_decode(wire,51,&received,true)==14);
    assert(output[0].iov_len==6 && output[1].iov_len==8 && !memcmp(first,header,6) && !memcmp(second,payload,8));
    assert(first[6]==0xcc && second[8]==0xdd);
    struct iovec empty={NULL,0};message=(struct msghdr){.msg_iov=&empty,.msg_iovlen=1};
    assert(v2h_hos_message_encode(wire,sizeof(wire),&message,true)==29);
    assert(v2h_hos_message_decode(wire,29,&message,true)==0 && empty.iov_len==0);
    message=(struct msghdr){0};assert(v2h_hos_message_encode(wire,sizeof(wire),&message,true)==21);
    assert(v2h_hos_message_decode(wire,21,&message,true)==0);
}
static void malformed(void)
{
    unsigned char wire[64],name[16],data[1];struct iovec iov;
    for(size_t size=0;size<sizeof(literal);++size) {
        struct msghdr message=one(name,data,&iov);name[0]=0x77;data[0]=0x88;
        assert(v2h_hos_message_decode(literal,size,&message,true)==err(22));
        assert(name[0]==0x77 && data[0]==0x88 && iov.iov_len==1 && message.msg_namelen==16);
    }
    struct msghdr message=one(name,data,&iov);
    memcpy(wire,literal,46);wire[0]=7;assert(v2h_hos_message_decode(wire,46,&message,true)==err(22));
    memcpy(wire,literal,46);put32(wire+1,17);assert(v2h_hos_message_decode(wire,46,&message,true)==err(22));
    memcpy(wire,literal,46);put32(wire+21,2);assert(v2h_hos_message_decode(wire,46,&message,true)==err(22));
    memcpy(wire,literal,46);put64(wire+25,UINT64_MAX);assert(v2h_hos_message_decode(wire,46,&message,true)==err(22));
    memcpy(wire,literal,46);put32(wire+34,1);assert(v2h_hos_message_decode(wire,46,&message,true)==err(22));
    memcpy(wire,literal,46);put32(wire+42,2);assert(v2h_hos_message_decode(wire,46,&message,true)==err(22));
    put32(wire+38,MSG_TRUNC);assert(v2h_hos_message_decode(wire,46,&message,true)==2 && iov.iov_len==1);
    put32(wire+42,UINT32_MAX);assert(v2h_hos_message_decode(wire,46,&message,true)==err(84));
    message=one(name,data,&iov);assert(v2h_hos_message_encode(wire,45,&message,true)==err(40));
    assert(v2h_hos_message_encode(NULL,46,&message,true)==err(14));
    assert(v2h_hos_message_decode(NULL,46,&message,true)==err(14));
    assert(v2h_hos_message_decode(NULL,0,&message,true)==err(22));
    assert(v2h_hos_message_encode(wire,64,NULL,true)==err(14));
    assert(v2h_hos_message_decode(literal,46,NULL,true)==err(14));
    message.msg_name=NULL;assert(v2h_hos_message_encode(wire,64,&message,false)==err(14));
    message=one(name,NULL,&iov);assert(v2h_hos_message_decode(literal,46,&message,false)==err(14));
    message=one(name,data,&iov);message.msg_iovlen=17;
    assert(v2h_hos_message_encode(wire,64,&message,true)==err(22));
    assert(v2h_hos_message_decode(literal,46,&message,true)==err(22));
    message.msg_iovlen=1;message.msg_iov=NULL;
    assert(v2h_hos_message_encode(wire,64,&message,false)==err(14));
    message.msg_iov=&iov;
    message.msg_iovlen=1;iov.iov_len=65508;assert(v2h_hos_message_encode(wire,64,&message,true)==err(40));
    message=one(name,data,&iov);message.msg_controllen=1;message.msg_control=NULL;
    assert(v2h_hos_message_decode(literal,46,&message,true)==err(14));
#if SIZE_MAX > UINT32_MAX
    message=one(name,data,&iov);message.msg_controllen=(size_t)UINT32_MAX+1;
    assert(v2h_hos_message_encode(wire,64,&message,true)==err(84));
#endif
}
int main(void)
{
    literal_and_unaligned();reserve_and_send_decode();two_iov_and_empty();malformed();
    puts("Packed bytewise Horizon single-message codec checks passed.");return 0;
}
