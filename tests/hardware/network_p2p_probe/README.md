# Owned datagram-P2P probe

This freestanding Vita guest retains the UDP/TCP checks from `network_probe`
and adds shared physical ports, independent P2P virtual ports, per-socket
readiness, source virtual ports, compact/wide wire bytes, ordinary UDP fallback,
bind errors, automatic virtual ports and close isolation. All peers are owned
loopback sockets; wire expectations are literal byte arrays.

```sh
python3 tests/hardware/network_p2p_probe/build.py --sdk /path/to/vitasdk --output /private/p2p-probe
python3 tests/hardware/network_p2p_probe/verify-report.py /private/network-p2p-probe-v1.txt
```

The builder validates all 28 emitted import triples and the guest ELF; it never
installs or executes it. The guest writes `app0:/network-p2p-probe-v1.txt`, uses
bounded NBIO retries, cleans up and exits. A complete report has 89 ordered
PASS rows. Remove and verify absence of the old report before launching so
verification cannot accept a stale result. The verifier checks values, ranges
and failure errno as well as report order.

Switch execution must establish destination/source ancillary IP support and
actual packet routing. Secure/stream-P2P, multicast fan-out and external peers
remain outside this fixture's coverage. No game assets are used.
