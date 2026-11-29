#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "net_horizon_cmsg.h"
int main(void)
{
    const unsigned char ip[4]={127,0,0,1};uint32_t address;memcpy(&address,ip,4);
    const unsigned char expected[24]={20,0,0,0,0,0,0,0,7,0,0,0,0,0,0,0,127,0,0,1,0,0,0,0};
    unsigned char output[40];memset(output,0xa5,sizeof(output));
    assert(v2h_hos_cmsg_ipv4(output,sizeof(output),0,7,address)==24 && !memcmp(output,expected,24));
    for(unsigned i=24;i<sizeof(output);++i)assert(output[i]==0xa5);
    assert(!v2h_hos_cmsg_ipv4(output,23,0,7,address));assert(!v2h_hos_cmsg_ipv4(NULL,24,0,7,address));
    uint32_t decoded=0;assert(v2h_hos_cmsg_read_ipv4(output,24,0,7,&decoded) && decoded==address);
    assert(v2h_hos_cmsg_read_ipv4(output,20,0,7,&decoded) && decoded==address);
    for(unsigned size=0;size<20;++size){decoded=0xdeadbeef;assert(!v2h_hos_cmsg_read_ipv4(output,size,0,7,&decoded) && decoded==0xdeadbeef);}
    const unsigned char arm32_layout[16]={16,0,0,0,0,0,0,0,7,0,0,0,127,0,0,1};
    assert(!v2h_hos_cmsg_read_ipv4(arm32_layout,16,0,7,&decoded));
    unsigned char multiple[40]={16,0,0,0,0,0,0,0,99};memcpy(multiple+16,expected,24);
    assert(v2h_hos_cmsg_read_ipv4(multiple,40,0,7,&decoded) && decoded==address);
    memset(multiple,0,sizeof(multiple));assert(!v2h_hos_cmsg_read_ipv4(multiple,40,0,7,&decoded));
    memset(multiple,0xff,4);assert(!v2h_hos_cmsg_read_ipv4(multiple,40,0,7,&decoded));
    assert(!v2h_hos_cmsg_read_ipv4(NULL,40,0,7,&decoded));assert(!v2h_hos_cmsg_read_ipv4(output,24,0,7,NULL));
    puts("Horizon ancillary IPv4 header padding, exact bytes and bounded parsing checks passed.");return 0;
}
