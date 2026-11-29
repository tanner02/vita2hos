# Owned missing-import tracer probe

Build with `python3 build.py --sdk /path/to/vitasdk --output /path/to/build`.
The builder compiles freestanding ARM and Thumb callers, creates two deliberately
unprovided imports in library 0x6f776e74, audits every other import against source,
and validates the resulting guest. It never executes or deploys the probe.

Each caller invokes its own import 64 times and checks NO_FUNC_NID in r0 and
an unchanged 0x12345678 in r1. Both assembly wrappers preserve eight-byte stack
alignment. The Thumb call crosses into an ARM import stub and returns to Thumb.
The probe writes /vita2hos/missing-import-probe.txt and exits automatically.

Requires a runtime containing 9a7eb87 or later. Old error stubs can pass the
register checks, so a PASS report alone is insufficient: the runtime log must
contain exactly two first-use records, one per owned import, with nonzero stub
and caller addresses. Check the report and complete single-run log using:

```
python3 verify.py missing-import-probe.txt log.txt --runtime COMMIT
```

Before a future deployment, preserve the active executable and its module/TLS
sidecars. This is a standalone guest: modules.txt and executable.tlsplan must
be absent, and launch-mode.txt must be absent or normal. Use the dedicated HOME
title and preserve global hbmenu configuration. Hardware execution requires a fresh versioned report and complete runtime log.

This does not verify floating/aggregate unsupported return conventions, actual
missing API implementations, trace-pool exhaustion on hardware, or a game boot.
It contains no proprietary code or assets.

With `--media-probe`, the builder emits v4 and writes the distinct
`missing-import-media-probe-v4.txt` report. MP4 load, loaded state and unload
must succeed with the diagnostic flag both absent and present. The report
records which mode was observed. The seven-word OpenFile rejection must return
a zero handle and preserve all guarded words. Both ARM/Thumb missing imports
still return NO_FUNC_NID with R1 preserved. Verify each mode's report and full
single-run log using:

```
python3 verify.py missing-import-media-probe-v4.txt log.txt --runtime COMMIT --media-probe
```

With logging enabled, separately retain `media-probe.txt`: it should contain
one module record, one MP4_OPEN_RESULT and two first-use owned-import records.
With logging disabled, clear stale reports before launch and verify no media
report was created. The generic runtime log still contains the two missing
import observations required by the verifier. v2/v3 reports described an older
diagnostic module gate and are rejected as evidence for v4.

These checks establish module availability and rejection/diagnostic ABI
contracts. They do not exercise MP4 parsing, decoding, audio or display playback.
Preserve reports and restore the original payload, sidecars and diagnostic mode
after a requested experiment.
