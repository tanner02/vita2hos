# Media performance diagnostics

The opt-in `media-probe.enabled` flag enables native wall-clock samples:

- `GXM_YUV_STAGE`: block acquisition, CPU mapping, optional YUV source allocation/copy, conversion/free and flush. `snapshot=0` reports the direct fallback. Compare `copy_us + convert_us` against earlier conversion-only samples.
- `GXM_YUV_CACHE`: allocation, source snapshot copy and cache publication.
- `AVC_PERF`: decoder lock/lookup, picture validation, packet send and frame emission, plus per-decoder call/output counts and elapsed time.
- `MP4_UNIT_PERF`: complete unit operation after its entry trace, including validation, locks, callbacks and existing diagnostics.
- `MP4_READ_PERF`: the actual read callback during unit operations; metadata-only reads do not consume this budget.
- `AVC_CADENCE`: decoder lifetime call/output counts, elapsed time and cumulative decode/send/emission time. Samples at 32, 64, 128, ... calls use a separate 16-record budget so early slow calls cannot consume the later samples.
- `MP4_IO_CADENCE`: per-file unit calls/delivered bytes and callback reads/bytes/time during unit operations, sampled at 32, 64, 128, ... unit completions with its own 16-record budget. Metadata preparation outside unit requests is excluded; failed unit operations count as calls, and reference operations can deliver repeated bytes.

Each category shares a process-wide atomic limit of 16 records. It samples the first four calls, calls taking at least 10 ms and every 128th call; AVC can also request a progress sample after one second. Counters continue after the record limit. Restart the title to reset budgets. Diagnostics are disabled when the flag is absent.

Times include scheduling and waits; they are not GPU execution times or game FPS. The first AVC emissions can include pre-existing frame diagnostics. A parent interval may include child diagnostic writes, while each record excludes its own write. Sampling is bounded but still affects an opted-in run. Decode output counts cover `sceAvcdecDecode`, not flush/stop outputs, and elapsed time starts at the first measured decode call. Compare matching scenes and use owned correctness probes before attributing a regression or optimizing a stage.

Controlled MP4 input retains up to four lazy 64 KiB windows (256 KiB per source). This lets sample-table reads and interleaved payload reads share the cache. Pause invalidates all ready windows; stop permits ready bytes but prevents a missing window from being filled. Large reads and HTTP(S) sources keep their direct callback behavior. If additional window allocation fails, the reader reuses existing storage.


Cache writers request a 64-KiB stdio buffer for their write-only temporary
streams. The target libc owns and frees that buffer on close; allocation
failure keeps a usable fallback stream. This specialization applies only to
the two cache implementation translation units, leaving the DKSH, exact-input
checks, serialization and compiler/cache revisions unchanged. Host/ARM checks
compare complete baseline/candidate cache files byte-for-byte and cross-load
both versions. Existing integrity, atomic-failure and budget checks still pass.

`tests/hardware/cache_stream_probe` documents a bounded native A/B test of
open/write/close timing, actual buffer size and byte readbacks. On Switch runtime `b7cc1a2`, 12 alternating pairs passed all 24 byte readbacks.
The actual buffers were 1 KiB baseline and 64 KiB candidate. Median native
open/write/close time was 60,339.5 us baseline versus 29,260.5 us candidate
(51.51% lower) for 22,684-byte files. The report SHA256 was
`692b257bd878faf37e6b7e63f31fec610e42559da8515f0c3d023e7b655def7f`.
This measures the owned file shape in the application root, including SD and
scheduling effects. It excludes validation reads/deletion and does not measure
large cache-directory metadata costs, full shader preparation or game FPS.
Both existing cache revisions were independently checked in the linked native
ELF, and the two cache objects reference the adapter while the baseline probe
and adapter itself retain ordinary fdopen.

With `media-probe.enabled`, failed texture-layout preparation also emits at
most 16 `GXM_TEXTURE_REJECT` netlog records per process. They include the
original four descriptor words, decoded format/type, sampler and gamma fields,
and the mip level that failed. The return value and draw rejection behavior
are unchanged. Use these records to distinguish an unsupported format from
unsupported descriptor settings; a repeated generic texture-error line alone
does not establish which field failed.

GXP cache persistence uses a low-priority native worker. Shader creation copies
each accepted identity/revision/payload into immutable owned memory. The queue
accounts for queued and active jobs, with 32 MiB and 4,096-job limits. Pending
reads return independent copies of the newest matching entry; identical latest
entries are deduplicated. Disk reads retain the existing complete validation
and can proceed independently of the writer lock. An empty pending queue uses
the existing reader directly, avoiding an extra identity hash on warm launches.
New background writes wait for 250 milliseconds without foreground cache API
activity and for all foreground calls to finish, including disk checks/reads.
This lets bursts of shader creation finish before optional persistence starts.
An active atomic write cannot be preempted. Continuous foreground activity can
defer persistence until the queue limits cause optional writes to be discarded.

This changes optional persistence scheduling, not shader generation or cache
serialization. Allocation/startup failure and queue pressure discard optional
writes. Diagnostic bypass is checked both when submitting work and by the
original writer. Normal shutdown cancels queued jobs and waits at most one
second for the active writer; a timeout or close failure requires native
process exit while retaining worker resources. Remote Stop exits the title
independently. Completion counters count writer attempts, not durable files.
Host/ARM checks cover ownership, exact keys, concurrent readers/producers,
corruption, bypass, capacity and failure paths. The worker uses priority 59,
within the generated runtime's ACI0 and ACID priority range of 28 through 59.
Startup diagnostics retain the exact native thread creation/start result.

Switch runtime `61b4c09927c0861fab20f0edb12798a27dc88918` passed the native
six-pair persistence probe with all 49 complete disk readbacks, pending-copy
checks and validated cleanup. For four writes per batch, median synchronous
caller time was 1,579,218.5 microseconds versus 73,627 microseconds for queued
submission (95.34% lower). Median asynchronous full completion was 1,645,517
microseconds, including the activity report and pending-read check. This moves
persistence off the caller's path; it does not demonstrate faster disk writes,
shader execution or game FPS. The complete report SHA-256 is
`dbc134bb234df063c91bb992d902e8de6357b1348013e5d8bf660b74583f68fe`.

A separate run received authenticated Remote Stop after an activity snapshot
reported four outstanding jobs and one active writer. Fresh HOME with A Start
confirmed title closure. Three completed owned entries passed full byte-level
validation before removal; the other six logged keys were absent. No directory
sweep was performed. Cache the fresh private host-control metadata early in a
run so Stop does not depend on SD HTTP reads during heavy filesystem activity.

The same runtime also passed the owned packed-input GPU regression: six input
representations, 24 expected pixel samples and the base draw checks, followed
by native exit zero and observed HOME. This exercises renderer integration;
the original game's rendering and gameplay still require separate validation.

An original-game run with runtime `61b4c09`, before the quiet scheduling change,
recorded 154 cold GXP shaders and 154 UAM cache hits after 42 address-layout
retries. Median GLSL, UAM and GXP cache-call times were 39,411, 292,354.5 and
218,082.5 microseconds respectively. These are diagnostic records, not an FPS
measurement or a controlled scene comparison. Foreground SD operations still
stalled while background writes ran; the logger also opens/closes its SD file
for every message. This motivated deferring persistence during shader bursts.
The run was stopped through privately cached native UDP control metadata;
fresh HOME confirmed closure even though SD HTTP reads were unreliable under
load. No full-game performance or rendering success is established by that run.

With quiet scheduling, Switch runtime
`ed99aac0d25d0bfb145ff18f6acf9b6ef4c8cbd8` passed the same six-pair probe and
all 49 validated readbacks/cleanup. Four-write median synchronous caller time
was 1,634,129 microseconds, queued submission 3,709.5 microseconds (99.77%
lower), and full asynchronous completion 2,092,939.5 microseconds. Completion
includes the intentional quiet delay and probe activity/readback work. This
is still an isolated persistence measurement. Report SHA-256:
`60293d3bef0614c42a7554f22bda915f0e26a7f5b2988a31b862ee3a6c79c41f`.
The unchanged packed-input GPU fixture also passed all 51 checks, including
six representations and 24 pixel samples, followed by native exit zero and
observed HOME. Both compiler cache revisions remain unchanged.

The subsequent original-game capture recorded 631 shader timing rows: 584
cold GXP entries and 47 GXP hits, with 583 observed UAM hit messages. The cold
group medians were 37,585 microseconds for GLSL, 11,772 for UAM and 8,851.5 for
GXP cache calls; the largest cache call was still 320,348 microseconds. These
samples differ from the earlier run, so they do not establish a matched-scene
or FPS speedup. Quiet scheduling relieves most median foreground delay while
individual SD stalls remain. UDP logging is best effort; packet loss was not
measured. No texture-reject or shader-failure records were observed. The
autosave information screen still showed rendering corruption, and gameplay
was not validated. This run used 13 layout retries, then closed through cached
native UDP Stop with an acknowledgement and fresh observed HOME.
