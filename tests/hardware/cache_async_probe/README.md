Create `/vita2hos/gxp-async-probe.enabled` to run this native probe before any
Vita executable is loaded. The original guest/modules/configuration stay in
place. Collect the fresh `gxp-async-probe-v1.txt` report, verify native exit and
observed HOME, then restore the original flag/report presence or contents.

The probe uses the production GXP cache directory and original atomic writer.
Each owned identity is 16,716 bytes; its structurally valid DKSH payload is
5,888 bytes and is never executed on the GPU. Nonce-derived keys must be absent
before use. Every persisted entry is loaded through the original complete
validator, byte-compared and removed. KEY report rows identify all 49 planned
files; existing cache entries are retained. Failures preserve unvalidated
files for inspection. No broad directory deletion is part of cleanup.

One unmeasured write warms directory-budget initialization. Six alternating
pairs then compare four synchronous writes with four asynchronous submissions.
The report records synchronous producer time, asynchronous producer time and
the time until all queued writes complete. Completion includes an activity
snapshot report and one immediate
pending-entry lookup/validation, plus polling granularity. The final report
requires 49 disk readbacks, six lookup checks and successful cleanup. A pending
lookup can legitimately fall through to disk if the worker is already done.

`verify-report.py` checks strict report order, every nonce-derived filename,
counts and timings. It does not establish freshness or native execution.
Producer latency measures deferred persistence, not improved disk throughput,
shader compilation time or game FPS. Switch shutdown/Remote Stop and renderer
regressions require separate observations.

For a separate Remote Stop run, privately cache fresh `host-control.json`
metadata as soon as the native control thread starts. Heavy SD activity can
temporarily make HTTP file reads unavailable; sending Stop with the cached
metadata uses the independent native UDP control thread. Metadata must belong
to the current native process, including after any address-layout restart.
Wait for an `ACTIVE` row with jobs still
pending before sending authenticated Stop. Preserve that incomplete report and
the acknowledgement, then observe HOME. Validated owned entries can be removed
by exact KEY filename afterward. An interrupted atomic write can leave a
temporary file for the existing abandoned-write cleanup on the next cache
budget scan; do not delete unrelated or unvalidated entries.
