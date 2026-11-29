#include "net_p2p.h"
#include <string.h>

size_t v2h_p2p_header(unsigned char out[6],uint16_t source,uint16_t destination)
{
    if(!out)return 0;
    out[0]=0xff;
    if(source<256 && destination<256) {
        out[1]=0xc3;out[2]=(unsigned char)source;out[3]=(unsigned char)destination;return 4;
    }
    out[1]=0x83;out[2]=(unsigned char)(source>>8);out[3]=(unsigned char)source;
    out[4]=(unsigned char)(destination>>8);out[5]=(unsigned char)destination;return 6;
}
int v2h_p2p_decode(const void *data,size_t size,V2hP2pPacket *out)
{
    if(!out)return V2H_P2P_MALFORMED;
    memset(out,0,sizeof(*out));
    if(!size)return V2H_P2P_NOT_PACKET;
    if(!data)return V2H_P2P_MALFORMED;
    const unsigned char *bytes=data;
    if(bytes[0]!=0xff)return V2H_P2P_NOT_PACKET;
    if(size<2)return V2H_P2P_MALFORMED;
    unsigned flags=bytes[1];
    if((flags&15)!=3 || (flags&0x30))return V2H_P2P_UNSUPPORTED;
    size_t offset=2,body=size-offset;
    if(!(flags&0x80)) {
        if(body<2)return V2H_P2P_MALFORMED;
        body=((unsigned)bytes[2]<<8)|bytes[3];offset+=2;
        if(body>size-offset)return V2H_P2P_MALFORMED;
    }
    size_t ports=(flags&0x40)?2:4;
    if(body<ports)return V2H_P2P_MALFORMED;
    if(ports==2) {out->source_port=bytes[offset];out->destination_port=bytes[offset+1];}
    else {
        out->source_port=(uint16_t)(((unsigned)bytes[offset]<<8)|bytes[offset+1]);
        out->destination_port=(uint16_t)(((unsigned)bytes[offset+2]<<8)|bytes[offset+3]);
    }
    out->payload=bytes+offset+ports;out->size=body-ports;out->wire_size=offset+body;
    return V2H_P2P_PACKET;
}
