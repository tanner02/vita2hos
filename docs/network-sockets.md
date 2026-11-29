# Network transport groundwork

`net_socket.c` provides a private descriptor table for guest sockets and epoll
objects. The SceNet export adapter validates guest buffers, publishes positive
Vita errno in the calling guest thread's TLS slot0x40, and preserves errno on
successful calls and ENOTINIT. Init/Term and runtime cleanup own the backend
lifecycle. The socket/epoll subset has host integration coverage and an owned
Switch loopback test. Original-game networking remains unverified.

Guest IDs occupy 0..1023 and never expose native file descriptors. In-flight
operations and epoll snapshots pin their socket objects. Close removes the
descriptor and its registrations before the native descriptor can be reused.
Network restart advances a generation, rejecting late creations from an older
session. Guest termination closes only owned objects; the runtime's socket
device, logging and remote terminate sockets remain borrowed.

Native sockets stay nonblocking. Guest blocking operations poll in bounded
slices and check close/abort state without holding the registry mutex during
native I/O. Partial stream reads return their consumed byte count when a later
wait is interrupted. The backend explicitly maps native errno names to Vita's
BSD numbers; encoded failures do not modify guest TLS themselves.

The current subset covers IPv4 UDP/TCP, bind/connect/listen/accept, addresses,
send/receive, shutdown, integer socket options and level-triggered readiness.
Epoll snapshots retain the full 64-bit user data, clear reserved/system output,
and discard registrations changed or removed while polling. Relative readiness
timeouts use microseconds in this private interface.

Still required: socket timeouts, remaining options, callback descriptors and
callback-aware waits. Stream-P2P, crypto/signature flags and unsupported options
return explicit errors.
Abort flags and timeout edge cases need comparison with the Vita providers.
`net_p2p.c` implements the plain datagram wire headers established by static
provider inspection: compact/wide source and destination virtual ports, with
implicit or explicit body length. `net_datagram.c` connects this framing to
datagram-P2P sockets and shared physical UDP endpoints. Each guest socket has
its own virtual port, peer filter and bounded receive queue. Connected P2P
matches take precedence, then local virtual-port matches, then ordinary UDP
receives unclaimed bytes. Compact/wide framing is hidden from P2P callers.
Crypto/signatures/extensions remain distinct unsupported formats.

Native poll tokens keep endpoints alive across close. Reusing an orphaned
endpoint drains its old kernel packets before attaching the new guest socket;
the drain is bounded under continuous input. Virtual readiness comes from
that socket's queue, while writability comes from native poll. Shared native
buffer capacity grows to cover larger virtual queues; a smaller queue setting
does not shrink another socket's backing buffer. Destination/source ancillary
IP metadata allows wildcard and specific local addresses to share a port.
When the native metadata option is unavailable, only identical local addresses
share an endpoint. This fallback does not provide wildcard/specific address
coexistence. The owned Switch test below verifies the native ancillary path.

The ARM32 client explicitly marshals Horizon's ancillary IPv4 records with a
16-byte padded header, 20-byte record length and 24-byte padded space. The SDK
copies control bytes unchanged, while its CMSG macros align using the client's
`long`. The runtime boundary therefore cannot use ARM32 CMSG padding for the
64-bit service. See the pinned libnx
[serializer](https://github.com/switchbrew/libnx/blob/34f912a264724258699fe18b3751c26e62dec9bc/nx/source/runtime/devices/socket.c#L801)
and [header](https://github.com/switchbrew/libnx/blob/34f912a264724258699fe18b3751c26e62dec9bc/nx/external/bsd/include/sys/socket.h).
Absent destination metadata remains unknown rather than inheriting another
socket's specific local address. The first uncorrected Switch probe failed
UDP send with EINVAL; subsequent native verification is recorded below.

The next owned attempt reached a successful message-service response but
crashed in the SDK decoder: an ARM32 LDRD loaded an eight-byte packed length
from an address ending in0x19. The runtime now uses a bounded bytewise codec
and the raw BSD message service for owned endpoints, preserving the native
socket device and its error translation. The serialized iovec length at byte25
never becomes an aligned integer pointer. A reusable endpoint workspace avoids
allocating a fresh message buffer for every poll or packet. Host codec/native
client tests cover the exact records and errors; the owned Switch result below
verifies the replacement against the real message service.

The default user-game virtual-port allocation branch uses32768..39999; explicit
virtual ports at or above32768 require privileged-provider behavior, which is
not exposed. Multicast/broadcast fan-out, secure/stream-P2P and precise connected
UDP ICMP error attribution remain unfinished. Shared native queue limits can
still drop UDP traffic before virtual dispatch under load.

The host tests use real loopback UDP/TCP with deterministic blocking-poll
interleavings. They check payloads and source addresses, peek/empty datagrams,
nonblocking errors, partial WAITALL cancellation, close plus descriptor reuse,
epoll modification during a wait, abort/destroy, all 1024 descriptors, restart
generation checks and preservation of a separate native socket. These tests
exercise the private backend; they do not establish Switch behavior on their
own.

At runtime commit `36a145e`, the owned Switch networking probe passed all 44
ordered checks: UDP payload/source address, NBIO encoded EAGAIN and positive
errno35, epoll readiness/full64-bit user data/deletion, TCP payload/echo, close
and Term. Its fresh report SHA256 was
`569269ffe762f86f3ea7af31fe886b91a6e9988c72f965811640d6d33c5f087a`.
The runtime reported normal exit0 and HOME showed the title closed. This does
not establish P2P routing, external connectivity, callback support or gameplay.

At runtime commit `ec9383a`, the expanded owned Switch probe passed all 89
ordered checks. It retained the earlier UDP/TCP coverage and verified shared
physical ports, separate wildcard/specific-address virtual sockets, per-socket
readiness and full64-bit user data, source virtual ports, literal compact/wide
wire bytes, ordinary UDP fallback, bind errors, automatic virtual ports and
surviving-peer operation after close. Its fresh report SHA256 was
`83f05e0f8a9c7f79d6e0dc9973fb08a814f22d7bc370abeb0bb9e897fa526e01`.
The runtime returned0 and HOME showed the title closed. The SDK's unsafe message
serializer/decoder were absent from the linked image. This is owned loopback
evidence, with the unfinished protocols and connectivity limits listed above.
