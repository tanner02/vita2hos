# Bounded native thread-context observer

Both `/vita2hos/media-probe.enabled` and `/vita2hos/thread-probe.enabled` must be
present. No observer worker is created otherwise. The observer starts only after
the guest images load and the thread manager initializes. The first native thread
focused by a successful MP4 metadata query becomes its target. After 1.5 seconds,
three samples are attempted at half-second intervals. No title addresses are
embedded, and no instructions or guest stack memory are read.

The thread registry read lock retains the target UID record and native handle
through pause, context capture and resume. A failed pause does not trigger a
resume. A failed capture still triggers resume after a successful pause. The
observer releases the registry lock and resumes the target before report or file
operations. A failed resume or damaged output guard invokes whole-process native
exit directly, without acquiring report locks. A pre-existing thread suspension
is rejected by the kernel's pause operation and is not undone by the observer.

The observer is stopped and joined before thread-manager quiescence or resource
teardown. A half-second join failure retains its resources and exits the native
process. Kernel SVC completion itself still requires kernel progress; this is a
diagnostic observer, not a guarantee against every kernel/driver stall. Authenticated
remote termination remains independent of the observer and thread registry.

`lookup=0` means the native UID record was found and sampling was attempted;
`lookup=-1` means no started, noncompleted record was available. The report includes
the pause/read/resume results, guards and copied PC/SP/LR/FP/PSTATE. Addresses are
observations, not an unwound stack. Sampling perturbs scheduling. A native syscall
or bridge PC does not by itself prove a fault in that primitive.

## Context ABI

The installed libnx32 header defines a 0x198-byte context. The Atmosphere ARMv8
kernel source uses a 0x320-byte context, including the 32-bit caller entry point.
Passing the SDK structure as a stack buffer would be unsafe for that output ABI.
The observer uses an explicit fixed-width, 16-byte-aligned 0x320-byte structure
with compile-time size/offset checks and surrounding canaries. It reads ARM32
SP/LR/FP from the appropriate saved general registers using the known process
ISA (`isa32=1`), rather than a mode bit in the kernel-sanitized PSTATE. The running kernel's
behavior must still be checked against an owned, known-PC fixture before using
this observer to diagnose a game.

The SDK also declares but does not link the context SVC stub. A small ARM wrapper
passes the output pointer and handle in r0/r1 to SVC 0x33 and returns its result.
The observer checks syscall capability hints before creating its worker.

`tests/hardware/mp4_decode_probe/build.py --thread-sampling` builds that fixture.
It emits `thread-probe-fixture-v1.txt` with its relocated spin-function address;
the build manifest records the audited function size. Its ordinary v2 report
remains 123 checks and 18 decoded frames. The unmodified metadata fixture checks
early-exit cancellation, and an absent thread-probe flag checks the default path.

Primary sources:

- [32-bit and 64-bit context SVC paths](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libmesosphere/source/svc/kern_svc_thread.cpp)
- [Kernel context structure](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libvapours/include/vapours/svc/svc_types_common.hpp)
- [Pause state validation and context capture](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libmesosphere/source/kern_k_thread.cpp)
- [Process ISA selection and PSTATE masking](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libmesosphere/source/arch/arm64/kern_k_thread_context.cpp)

## Focused sleep requests and legacy codec calls

With `media-probe.enabled`, metadata-focused native threads record their first
four `sceKernelDelayThread` requests as `KERNEL_DELAY`, including the requested
microseconds and immediate caller. This has a separate budget from mutex events;
repeated metadata queries do not replenish it. Finishing the media lifecycle
invalidates every thread's focus. Sleep duration and return behavior are unchanged.

The legacy video exports now implement typed query and initialization calls
(NIDs `6731BB2D` and `230A78FF`). Their `AVC_API_RESULT` operation numbers are
9 and 10 respectively, with the same bounded per-operation logging as the
public decoder calls. A successful query or init establishes that operation's
result; it does not establish decoded frames or successful presentation.
Earlier builds emitted raw-register `AVC_LEGACY_RESULT` rows and returned an
unavailable error. See [codec memory](codec-memory.md) for workspace ownership.

`MP4_UNIT_CALL` records the first four entries per unit API, including calls
rejected before acquiring a valid MP4 file. Operations 0, 1 and 2 mean
GetNextUnit, GetNextUnit2Ref and GetNextUnit3Ref. Records contain the raw pointer
value without reading it; result records still describe completed operations.
`AUDIODEC_API_RESULT` records library init, context-size query, create and
external create as operations 0 through 3. Each operation logs its first four
results and its first error, with codec and caller. These diagnostics preserve
return values and do not add support for an unavailable audio codec.

With AAC enabled, `AAC_FRAME` records the first four successful audio decodes
with the handle, consumed bytes, samples per channel, channels and sample rate.
Its counter is protected by the audio decoder lock. A record establishes decoded
PCM, without establishing audible output or video presentation.

Scene texture timing also reports lookup (memory ownership and mip layout), cache
lookup/comparison, preparation (samplers, uploads, image and binding commands),
and descriptor staging/barrier/binding microseconds. These are CPU tick intervals,
including scheduling delays, not GPU execution time. `texture_source_bytes` is
the summed logical source span considered, not measured bytes read or compared.


## On-demand UID sampling

Adding `/vita2hos/thread-probe.requests.enabled` selects on-demand mode instead
of the automatic first-MP4 target. Both original opt-in flags are still required.
No request polling or report creation occurs when this extra flag is absent.
The observer accepts any positive guest UID from a current thread trace; it
contains no game names, entry addresses or fixed UID selectors.

At startup it truncates `thread-probe.txt` and publishes
`thread-probe.status.json`. The status contains a 64-bit launch epoch, phase,
last sequence, UID, accepted count and completed sample count. The epoch is a
freshness tag from the native monotonic tick clock; authenticated SD access is
the authorization boundary. A status file is not proof of a running title.

Fetch fresh status, then create a request locally:

```sh
python tools/thread-probe-request.py --status-file PRIVATE_STATUS.json \
  --uid 0x123 --output request-1.bin
```

Upload those exact bytes through authenticated SD access to
`/vita2hos/thread-probe.request`. Wait for the matching epoch/sequence to reach
`completed` with three samples before submitting another request. The 32-byte
record is little-endian: `V2HTHR1` plus newline (8 bytes), epoch u64, increasing
sequence u64, positive signed guest UID u32, and zero reserved u32. Truncated,
oversized, stale, duplicate, invalid-UID and reserved-bit requests are ignored.
The encoder refuses an existing output file and exhausted or busy status.

Requests are checked at most four times a second. Each accepted request takes
three samples half a second apart. At most eight requests (24 samples) are
accepted in a launch, and listening ends after ten minutes. Requests work before
or after media initialization and can select different UIDs. They do not use the
bounded media report's row budget. A nonexistent or completed UID produces lookup
failure rows rather than reading an expired thread handle.

The capture/resume and fatal-exit rules above also apply. Only after capture
returns and releases its registry lock does the observer append a report row.
Fatal capture results take native exit before writing report/status. Report
failure ends sampling; a stop interrupts waits between samples and joins the
worker. Remote Stop remains a separate native thread. Status is written through
a temporary file; SD backends without rename replacement may expose brief
absence while the complete file is replaced, so readers must retry absence.

Host ASan/UBSan and ARM UBSan checks cover the unaligned byte codec, malformed
records, epoch/sequence replay rejection, eight-request limit, retargeting,
listener deadline, cancellation between samples, fatal capture without report
writes, and report-I/O failure. The original automatic observer checks still
pass. `tests/hardware/thread_request_probe` supplies two independent owned spin
loops for checking actual UID/PC capture and resume on Horizon. The request extension passed owned Switch validation on runtime `cb5c9df`: six
contexts across two different guest UIDs, all PCs inside their respective
dynamic 52-byte spin ranges, and successful pause/read/resume/guard checks.
Stale-epoch and 33-byte requests were ignored; leaving a duplicate request did
not add samples. The guest passed 13 checks and exited natively with status0;
HOME showed A Start. The sample report SHA256 was
`7b4333d78c398483eba39a449ceed34c7f6f0cd5d1c8e38beb2753cc6ad23ca6`.
This establishes the capture ABI on this console; it does not establish a
game wait cause or diagnostic overhead under every workload.
