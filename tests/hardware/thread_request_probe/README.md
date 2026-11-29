Owned public Vita API fixture for validating the on-demand native thread sampler
before sampling a game. This folder contains no proprietary input. The guest
uses two public sceKernelCreateThread workers at priority 0x10000100, stack
16384, affinity 0. Each runs a separate noinline/used ARM spin body which only
reads a shared volatile stop flag and updates its own saturating volatile
counter; no HLE calls or callbacks occur inside either spin body.

Build from the repository root in WSL Ubuntu-26.04 as root:

```sh
python3 tests/hardware/thread_request_probe/build.py \
  --sdk /work/vitasdk-hardware/vitasdk --output /work/codex-thread-request-probe
python3 tests/hardware/thread_request_probe/test_verify_report.py
```

The builder uses the repository's pinned Vita headers explicitly, compiles
freestanding ARM with warnings as errors, links installed public SDK stubs,
audits every exact library/NID/symbol triple against the current runtime source,
and runs tools/guest_elf.py validate_guest. manifest.json records source/guest
SHA256, relevant pinned header hashes, all nine imports, validation results,
and arm-vita-eabi-nm -S spin_one/spin_two link addresses and sizes. symbols.txt
and creation.txt retain raw symbol/import evidence. The builder performs no
installation or execution and makes no SDK or runtime changes.

The guest truncates app0:/thread-request-fixture-v1.txt before work. After both
workers start it immediately emits two WORKER rows containing their exact
positive guest UIDs and dynamic function pointers as eight hexadecimal digits.
Main then delays for 40 seconds, providing the desktop time to submit sequence1
for worker one followed by sequence2 for worker two. It sets stop, waits up to
five seconds per worker, verifies zero worker statuses, deletes both workers,
checks both counters are positive, emits cleanup/complete PASS rows and calls
ExitProcess0. A failed wait records FAIL and parks in DelayThread without
tearing down a possibly live worker. Failed deletes also park. Report writes
are bounded and checked; report I/O failure prevents successful completion.

Validate the finished guest report alone, or include the native samples:

```sh
python3 tests/hardware/thread_request_probe/verify-report.py /path/to/thread-request-fixture-v1.txt
python3 tests/hardware/thread_request_probe/verify-report.py /path/to/thread-request-fixture-v1.txt \
  --samples /path/to/thread-probe.txt --manifest /work/codex-thread-request-probe/manifest.json
```

The verifier requires the exact complete guest report, including ordered PASS
rows, positive distinct signed guest UIDs, distinct aligned dynamic spin
pointers, nonzero progress, zero wait/delete results and final cleanup/complete.
Optional sample verification requires exactly two ordered requests (sequence1
and2), three samples each (index0/1/2), matching worker UIDs, lookup/pause/read/
resume0 and paused/resumed/guards/isa32=1. Every PC must fall inside its worker's
reported dynamic spin pointer through pointer+manifest symbol size (exclusive).
The manifest's static link addresses cannot establish runtime addresses after
relocation and are deliberately not used for that check. All sample epochs
must match the nonzero native report header epoch. Fresh execution and epoch
freshness against the current launch status, exact installed payload identity,
and observed native process exit0 require separate evidence from the operator.

A separate Switch run on runtime `cb5c9df` passed all 13 guest checks and six
native context samples across both dynamic spin ranges. Native exit0 and HOME
closure were observed; see `docs/thread-probe.md`. The builder and synthetic
verifier tests alone establish neither execution nor sampler outcomes.
