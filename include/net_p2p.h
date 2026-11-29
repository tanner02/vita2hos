#ifndef VITA2HOS_NET_P2P_H
#define VITA2HOS_NET_P2P_H
#include <stddef.h>
#include <stdint.h>
enum {V2H_P2P_NOT_PACKET=0,V2H_P2P_PACKET=1,V2H_P2P_MALFORMED=-1,V2H_P2P_UNSUPPORTED=-2};
typedef struct {
    uint16_t source_port,destination_port; /* Host-order virtual ports. */
    const unsigned char *payload;
    size_t size,wire_size;
} V2hP2pPacket;
/* Plain datagram-P2P framing only. Crypto, signatures, extensions and stream
 * P2P remain distinct unsupported protocols, never plain UDP payloads. */
size_t v2h_p2p_header(unsigned char out[6],uint16_t source,uint16_t destination);
int v2h_p2p_decode(const void *data,size_t size,V2hP2pPacket *out);
#endif
