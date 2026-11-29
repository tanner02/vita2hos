#ifndef V2H_NET_HORIZON_MESSAGE_H
#define V2H_NET_HORIZON_MESSAGE_H
#include <sys/socket.h>
#include <stdbool.h>
#include <stddef.h>

/* Private single packed version-8 message; no wire alignment.
 * Wire storage is separate from the msghdr, iovec descriptors and borrowed
 * name/data/control buffers. Those host mappings remain valid for the call.
 * Encode returns bytes used and initializes the service-output msglen to zero.
 * Decode returns msglen, retaining all buffer pointers and updating lengths,
 * iov count and flags. Only receiving mode copies into borrowed buffers.
 * Errors are encoded 0x80410100 | positive Vita errno. No TLS writes occur.
 * Malformed input: EINVAL22; small encode buffer/payload limit: EMSGSIZE40;
 * null nonempty mappings: EFAULT14; integer representation overflow: EOVERFLOW84.
 * Decode permits unused bytes after the complete record (size may be capacity).
 */
int v2h_hos_message_encode(void *wire,size_t capacity,const struct msghdr *message,bool sending);
int v2h_hos_message_decode(const void *wire,size_t size,struct msghdr *message,bool receiving);
#endif
