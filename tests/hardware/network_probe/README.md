# Owned networking probe

This freestanding Vita guest uses only public APIs and loopback peers. It
checks network initialization, positive per-thread errno, NBIO UDP payloads
and source addresses, epoll readiness and full 64-bit user data, registration
deletion, TCP connection/payload/echo, descriptor close and termination.

Build without installing or launching:

```sh
python3 tests/hardware/network_probe/build.py --sdk /path/to/vitasdk --output /private/network-probe
```

The builder audits all 26 library/NID/symbol triples against runtime exports
and validates the produced guest ELF. It does not prove native execution.
The guest writes `app0:/network-owned-probe-v1.txt`, uses bounded NBIO retry
loops and exits after its report. A complete run has 44 PASS rows.

Retrieve a fresh report after launch and check it with:

```sh
python3 tests/hardware/network_probe/verify-report.py /private/network-owned-probe-v1.txt
```

The verifier checks the complete ordered report and literal error/user-data
values. Freshness must be established by removing the prior report before
launch and observing the new file. P2P, socket timeouts, callbacks and physical
network connectivity require separate tests. This probe does not use game
assets or external network peers.
