# Network transport groundwork

`net_socket.c` provides a private descriptor table for guest sockets and epoll
objects. It is compiled into the runtime but is not yet connected to SceNet
exports or its lifecycle. The existing game still encounters unsupported socket
imports. This is groundwork for that implementation, not a networking
compatibility claim.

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

Still required before integration: guest memory and TLS errno adapters,
lifecycle wiring, Vita P2P transport and virtual-port semantics, socket timeouts,
remaining options, callback descriptors and callback-aware waits. P2P types,
crypto/signature flags and unsupported options currently return explicit errors.
Abort flags and timeout edge cases need comparison with the Vita providers.

The host tests use real loopback UDP/TCP with deterministic blocking-poll
interleavings. They check payloads and source addresses, peek/empty datagrams,
nonblocking errors, partial WAITALL cancellation, close plus descriptor reuse,
epoll modification during a wait, abort/destroy, all 1024 descriptors, restart
generation checks and preservation of a separate native socket. These tests
exercise the private backend; Switch and original-game networking remain to be
verified.
