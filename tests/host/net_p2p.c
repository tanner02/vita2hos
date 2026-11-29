#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "net_p2p.h"

int main(void)
{
    /* Literal wire-byte oracles, independent of the encoder. */
    const unsigned char compact[]={0xff,0xc3,1,255,0x00,0xff,0x42};
    const unsigned char wide[]={0xff,0x83,0x12,0x34,0xab,0xcd,0x00,0xff,0x42};
    const unsigned char explicit_compact[]={0xff,0x43,0,5,1,255,0x00,0xff,0x42,0xee};
    const unsigned char explicit_wide[]={0xff,0x03,0,7,0x12,0x34,0xab,0xcd,0x00,0xff,0x42,0xee};
    const struct {const unsigned char *bytes;size_t size,consumed;unsigned source,destination;} cases[]={
        {compact,sizeof(compact),sizeof(compact),1,255},
        {wide,sizeof(wide),sizeof(wide),0x1234,0xabcd},
        {explicit_compact,sizeof(explicit_compact),sizeof(explicit_compact)-1,1,255},
        {explicit_wide,sizeof(explicit_wide),sizeof(explicit_wide)-1,0x1234,0xabcd},
    };
    for(unsigned i=0;i<4;++i) {
        V2hP2pPacket packet;
        assert(v2h_p2p_decode(cases[i].bytes,cases[i].size,&packet)==1);
        assert(packet.source_port==cases[i].source && packet.destination_port==cases[i].destination);
        assert(packet.size==3 && !memcmp(packet.payload,"\x00\xff\x42",3) && packet.wire_size==cases[i].consumed);
    }
    unsigned char header[6];assert(v2h_p2p_header(header,1,255)==4 && !memcmp(header,compact,4));
    assert(v2h_p2p_header(header,0x1234,0xabcd)==6 && !memcmp(header,wide,6));
    assert(v2h_p2p_header(header,255,255)==4);assert(v2h_p2p_header(header,256,255)==6);
    assert(v2h_p2p_header(header,255,256)==6);assert(!v2h_p2p_header(NULL,1,2));
    V2hP2pPacket packet;
    assert(!v2h_p2p_decode(NULL,0,&packet));assert(v2h_p2p_decode(NULL,1,&packet)==-1);
    assert(!v2h_p2p_decode("raw UDP",7,&packet));assert(!packet.payload && !packet.size);
    for(size_t size=1;size<4;++size)assert(v2h_p2p_decode(compact,size,&packet)==-1);
    for(size_t size=2;size<6;++size)assert(v2h_p2p_decode(wide,size,&packet)==-1);
    for(size_t size=2;size<9;++size)assert(v2h_p2p_decode(explicit_compact,size,&packet)==-1);
    const unsigned char truncated[]={0xff,3,0xff,0xff,0,0,0,0};
    assert(v2h_p2p_decode(truncated,sizeof(truncated),&packet)==-1);
    const unsigned char empty[]={0xff,0xc3,1,2};
    assert(v2h_p2p_decode(empty,sizeof(empty),&packet)==1 && !packet.size);
    for(unsigned flags=0;flags<256;++flags) {
        unsigned char bytes[16]={0xff,(unsigned char)flags};
        int result=v2h_p2p_decode(bytes,sizeof(bytes),&packet);
        if((flags&15)!=3 || (flags&0x30))assert(result==V2H_P2P_UNSUPPORTED);
        if(result==V2H_P2P_PACKET)assert(packet.wire_size<=sizeof(bytes) && packet.payload+packet.size<=bytes+sizeof(bytes));
    }
    puts("Vita plain datagram-P2P compact/wide/explicit-length wire framing checks passed.");return 0;
}
