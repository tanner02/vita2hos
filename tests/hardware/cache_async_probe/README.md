Create `/vita2hos/gxp-async-probe.enabled` to run this native probe before any
Vita executable is loaded. The original guest/modules/configuration stay in
place. Collect the fresh `gxp-async-probe-v1.txt` report, verify native exit and
observed HOME, then restore the original flag/report presence or contents.

The equivalent UAM storage probe uses `/vita2hos/uam-async-probe.enabled` and
`/vita2hos/uam-async-probe-v1.txt`. Verify that report with
`python verify-report.py --kind uam /private/uam-async-probe-v1.txt`.
It uses `/vita2hos/shader-cache` and the backend revision, with the same counts,
alternating pairs, owned inputs and complete disk readbacks described below.
The production compiler's UAM cache calls share the existing GXP writer, quiet
interval, memory quota and shutdown policy. Pending keys include cache kind,
directory, revision, stage and exact source; reads preserve capacity checks and
return independent copies. A per-source storage adapter changes scheduling
without changing shader output, disk validation or bytecode compatibility keys.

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

Runtime `38d71f4` passed the UAM probe's six alternating pairs, six pending-entry
checks and 49 complete disk readbacks. All 49 exact owned paths were independently
confirmed absent afterward. Median four-entry submission was 553,434.5 us for
the original synchronous writer versus 1,891 us for the queue (99.66% lower
producer latency). Median asynchronous completion was 843,388 us, including the
quiet interval and diagnostic work. Directory-budget warm-up was outside the
timed pairs. This measures deferred persistence, not faster disk throughput,
complete compilation or FPS. The existing GXP probe also passed its 49 disk
readbacks on the same runtime; an HTTP progress read during that regression
means its timings are not used as a controlled performance comparison.

Host ASan/UBSan and emulated ARM UBSan passed the existing seven cache scenarios
and an additional UAM scenario covering separate directories, immutable inputs,
newest pending values, short capacity, allocation failure, shared quota pressure,
durable cross-load and stopped-worker fallback. Host TSan passed normal, quiet
and UAM scenarios. Native object inspection verified that compiler calls target
the asynchronous adapter and the worker targets the original disk functions.
The measured frontend and backend compatibility fingerprints remained identical
to runtime `48e416f`; no cache revision was forced or substituted.

The same `38d71f4` runtime also passed the existing draw-v22 GPU regression:
18 cases (16 rendering cases and two expected polygon-mode refusals), 72 exact
pixel checks and clean process/launch/load closure followed by observed HOME.
Its report SHA-256 remained
`2e126b3e75c55976e7832ddf39475d4f2fe222a7be95b08c9099e369a343792f`.
This does not resolve the game's boxed-glyph/alpha rendering fault.
