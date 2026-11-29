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

Still required: Vita P2P transport and virtual-port routing, socket timeouts,
remaining options, callback descriptors and callback-aware waits. P2P types,
crypto/signature flags and unsupported options currently return explicit errors.
Abort flags and timeout edge cases need comparison with the Vita providers.
`net_p2p.c` implements the plain datagram wire headers established by static
provider inspection: compact/wide source and destination virtual ports, with
implicit or explicit body length. This parser is not yet connected to a shared
UDP endpoint or guest P2P socket. Crypto/signatures/extensions remain distinct
unsupported formats.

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
