Owned public Vita API probe for the native NetCtl adapter. The only report is
`app0:/net-control-probe-v1.txt`; the builder creates `net-control-probe.suprx`
and `manifest.json` in the explicitly requested private output directory.

```sh
python3 tests/hardware/net_control_probe/build.py \
  --sdk /work/vitasdk-hardware/vitasdk --output /work/codex-net-control-probe
python3 tests/hardware/net_control_probe/verify-report.py /path/to/net-control-probe-v1.txt
```

The guest requires an already connected IPv4 host network. It checks eight
lowest-free callback IDs, capacity/error/reuse behavior, synchronous initial
IP-obtained event3 with matching opaque arguments, callback reentry into public
GetState/GetResult, self-unregistration, and repeated polls without duplicates.
The initial event and unobserved-result expectations describe this host adapter;
they do not establish full Vita network daemon conformance.

GetInfo codes15 through19 are reported as actual IPv4 text. Each successful call
must preserve 16-byte guards and zero every unused byte of the full 256-byte
union. Invalid/unsupported calls must leave the destination unchanged. A separate
SceNet TCP socket binds to the exact reported nonzero, non-loopback unicast IP
at port0. Getsockname must return identical address bytes and a positive port.
This checks real interface ownership and byte order without an external peer.

Term/reinit must clear registrations and generate a fresh initial event. A final
worker runs CheckCallback with a callback that calls public
`sceKernelExitThread(73)`. Main waits at most five seconds and verifies status73,
deletes the worker, then unregisters the callback. The progress row
`WAIT unregister_after_exit` identifies a stranded callback gate if unregister
does not return. Main can be stopped remotely in that case. If the worker wait
fails, the guest records FAIL and parks with DelayThread rather than tearing
down an image containing an unverified live worker. All successful runs clean up
and request ExitProcess0.

The builder compiles freestanding ARM code with warnings as errors and uses the
repository's pinned public Vita headers, whose callback return type is void*.
It links installed VitaSDK public stubs, audits every library/NID/symbol triple
against runtime source exports, validates the converted guest ELF, and records
source/guest/header SHA256 values. It performs no installation or execution and
does not modify SDK metadata.

`expected-report.json` defines the exact header, PASS values/order, five IPv4
rows, progress row, and final count. The verifier rejects missing, reordered,
extra, malformed or FAIL rows. Fresh execution and native process exit0 require
separate evidence; a passing report alone proves neither. The builder does not execute the fixture. A separate Switch run on runtime
`9f97e7f` passed all 47 checks and exited natively with status0; see
`docs/net-control.md`. No Vita execution has been performed.
