# Host regression checks

Run on Linux or WSL with a C compiler that supports AddressSanitizer and
UndefinedBehaviorSanitizer:

```sh
git submodule update --init external/mlib external/dlmalloc external/vita-headers external/Vita3K
git -C external/Vita3K submodule update --init --depth 1 external/pugixml external/LibAtrac9
sh tests/host/run.sh
```

The ARM NEON RGBA converter has a separate cross-execution check. With an
ARM Linux compiler, its sysroot and QEMU user emulator installed:

```sh
arm-linux-gnueabihf-gcc -std=gnu11 -O2 -Wall -Wextra -Werror -mfpu=neon -mfloat-abi=hard \
  -fsanitize=undefined -fno-sanitize-recover=all -Iinclude tests/host/video_frame.c -lm -o /tmp/video-frame-arm
qemu-arm -cpu cortex-a15 -L /usr/arm-linux-gnueabihf /tmp/video-frame-arm
```

This executes the actual NEON branch against the frozen scalar pixel arithmetic
and independent floating-point oracle. It covers unaligned planes/output, odd
dimensions, SIMD boundary widths, all RGB formats/coefficients and alpha,
whole-buffer padding, and inaccessible pages immediately after input/output.
The normal host sanitizer run exercises the scalar fallback. Emulation proves
neither Switch execution nor speed. The native build uses softfp with base PCS
only for this conversion file; Linux cross-test hard-float is its own platform ABI.

The test compiles the production `SceLibKernel.c` module against the pinned
Vita headers and mlib dictionary implementation. Small libnx/deko3d stubs
allow it to run without the Nintendo Switch toolchain. It checks unknown,
closed, and wrong-type descriptors, file reads after seeks, absolute and
relative seek positions, and invalid seek arguments. Utility checks cover
binary and text round trips, empty and missing files, non-seekable input,
oversized sparse files, and write errors (including buffered errors on close).
The utility tests use Linux `/proc` and `/dev/full`. Build artifacts are
created in a temporary directory and removed on exit.

Module checks exercise function lookup and require pointer-bearing export
sections to remain writable in non-PIC objects, as required by Switch loader
relocation. The runner uses `readelf` from binutils for this check.

GXM checks exercise the production uniform-upload function, covering F32 and
F16 scalar/vector arrays, partial updates, array padding, invalid parameters,
and binary16 rounding and special values. The host compiler's `_Float16`
conversion provides an independent reference for 100,000 binary32 samples.
Integer and packed C10 uniform conversion remain unsupported.

SceLibc checks resolve the production library through its NIDs and exercise
allocation/reallocation/free, overlapping moves, numeric parsing and a sorting
callback. These host tests cannot prove the ARM32 ABI; the Switch build remains
the compile/link check, and console runs are needed to verify execution.

SceSysmem checks cover requested alignment, zero-filled memory, CDRAM alignment,
invalid and freed UIDs, interior/end address lookup, malformed options, mapping
failure cleanup, and 1,000 allocation/free cycles. GPU mapping is simulated;
these checks do not establish real GPU visibility or cache behavior.

Staging-pool checks cover exact device/size/memory-flag matching, active ownership,
reuse only after retirement, failed allocations, byte/count limits and final
cleanup. Texture/descriptor and uniform checks run 100 simulated scenes with
different data in each draw: two snapshots remain distinct within a scene and
reuse two native blocks across scenes. Reused texture memory is flushed again;
reused uniform and descriptor padding is cleared, and mapping/flush failures
do not publish a snapshot. Native integration retains the GPU-idle retirement
wait and invalidates GPU shader/data, image and descriptor caches before reuse.
The idle pool is capped at 32 MiB and 256 blocks per context. Host checks establish
ownership and contents, not native cache visibility or a frame-rate improvement.

SceLibm checks call float and double exports by NID, including trigonometry,
roots, powers, output-pointer arguments, mixed float/integer arguments, signed
zero, infinities and NaNs. They use the host math library; target newlib's
numerical edge behavior and the Vita calling convention need console checks.

Texture-state checks exercise linear descriptor initialization, zero-dimension
rejection, point/linear filter changes, supported address modes and safe aliases,
data-pointer updates, null pointers, and preservation of unrelated descriptor
bits. Mipmapped filters and border-ignore modes remain unsupported.

Texture-layout checks cover format/channel translation for uncompressed
normalized and floating-point textures, eight-pixel source row padding,
explicit stride decoding, and rejection of unsupported layouts without changing
the output. Compressed, packed, gamma-corrected and cube textures still need
support. Host checks cannot establish GPU sampling results.

Texture-staging checks verify rectangular Morton layouts against independent
recursive fixtures, non-power-of-two swizzled images, 32x32 tiled images,
1/2/4/8-byte texels, short row repacking, padding, allocation failures, and
explicit lifetime retirement. The renderer retains staging blocks through the
scene and waits for the GPU before releasing them at the next scene or context
destruction. This conservative synchronization can stall rendering; performance
and hardware cache visibility remain unverified.

Event-flag checks use real pthread mutexes, condition variables and threads to
exercise FIFO bit consumption, AND/OR matching, clear modes, timeouts,
cancellation, deletion with a blocked waiter and single-waiter rejection.
Priority attributes, openable flags and callback dispatch are unsupported.
The libnx condition-variable implementation and Switch scheduling remain
hardware validation items.

The remaining single-threaded checks do not validate Switch ABI details, locking,
concurrent close operations, or hardware behavior. A Switch build and console
testing are still required for those.

The shader-output cache uses `shader-cache` under the runtime root. An entry
must match the exact GLSL source, stage and build-derived backend revision;
its payload checksum and the shared DKSH structural checks must pass before
returning independently owned storage. Missing, corrupt, incompatible or
unreadable entries follow the normal compiler path. Cache writes never turn a
successful compilation into failure. The backend revision includes the SDK,
deko3d library, compiler patches, toolchain/options and wrapper, allowing reuse
across unrelated HLE changes. The current-input diagnostic flag bypasses cache
reads so compiler timing and crash evidence remain meaningful.

Completed managed entries are capped at 128 MiB and 16,384 files; larger-than-
2-MiB source strings and larger-than-8-MiB binaries compile without caching.
Writes publish a completed same-directory temporary file, with at most one
additional entry's temporary storage during replacement. Strictly named
abandoned cache temporaries are cleaned during the initial budget scan; unknown
files are preserved. Once full, existing entries still load and new writes are
skipped. Cache budgets and files are managed under the serialized compiler lock.

Cache checks flip every byte of an entry, truncate at every offset, append data,
reject a structurally invalid DKSH with a matching checksum, and cover source,
stage, revision, capacity, allocation, write/rename failures, budgets and temporary
cleanup. Compiler integration covers cold/hit behavior, caller-buffer guards,
diagnostic bypass, corrupted-entry fallback, unavailable cache storage and eight
cold concurrent callers producing only one compilation. The original compiler
failure-contract fixture disables disk caching so invalid SDK output and compiler
failure paths continue to execute. Native cold/warm rendering remains a hardware
validation requirement.

Silent AudioIn checks cover VOICE and RAW configurations, exact guarded mono
buffer writes, first and subsequent capture deadlines, delayed consumers,
overlapping-read rejection, close/reopen during a pending read, stale handles,
and shutdown. A fake clock and a sleep hook make the timing and interleavings
deterministic; these do not establish Switch scheduling or game startup progress.

Executable layout checks cover actual arena-base alignment, successive segment
placement, ELF alignments 0/1, power-of-two validation, capacity limits, and
pointer/integer overflow. They exercise the production placement helper rather
than the complete ELF/SELF parser; file-bound and relocation-record validation
remain separate work.

Address-translation checks cover separate executable/write aliases, data
segments with a shared address, gaps, segment ends, and arithmetic overflow.
The import resolver now validates record sizes and maps NID/entry/stub ranges
through their owning segments; complete title import coverage remains unproven.

Executable-format checks cover every truncated length below a SELF header,
exact ELF/SELF magic matching, and file ranges at EOF and integer limits.
The production loader passes source lengths through VPK extraction and checks
tables/payload ranges before reading them. These helper tests do not establish
complete malformed-file safety; imports and relocation records need additional
validation and end-to-end fixtures.

ARM relocation checks exercise the production relocation routine with short
and long records, unaligned input streams, absolute/relative writes, ARM branch
patches, truncation, invalid segments/offsets, unknown/secondary relocations,
and branch range failures. Unsupported secondary relocations fail explicitly.

Thread-runtime checks use a simulated libnx thread to exercise missing IDs,
zeroed TLS, startup-failure cleanup and retry, duplicate-start rejection,
normal return status and timeout error translation. They do not establish real
thread scheduling or deletion concurrency. Reusing a completed thread requires
additional lifecycle support; the current wrapper rejects a second start.

Named condition checks use production synchronization code with pthread-backed
native waits. They cover typed UID lookup, FIFO and priority selection, targeted
and broadcast wakeups, mutex reacquisition, timeout in both wait phases, mutex
and condition deletion, recursive counts, and public/raw export NIDs. Named
waits share the existing lightweight reference policy: release/reacquire one
count, and return errors without reacquisition. These policies follow the pinned
Vita3K source and still need firmware comparison. Open/close-by-name, callback
waits and condition-info queries remain unimplemented.

Color-surface gamma checks cover NID dispatch, descriptor copies, resetting to
linear, unsupported selective GR/layout modes, and unchanged descriptors after
errors. Linear ABGR8 BGR mode selects an sRGB render attachment view while
load/store image copies retain their UNORM view. Draw probe v7 / visible cube v3
adds a console-only mid-gray RGB/alpha readback and a linear-reset pass. Native
sRGB encoding and destination blending remain unverified until console runs;
these host checks do not establish pixel accuracy. Surface clipping is pending.

Render-surface checks cover 1x/2x/4x image type and sample-mode selection,
matching color/depth attachments, a single-sample resolve target only when
needed, view ownership, and complete rollback at each allocation step. Resolve
checks require equal source/destination dimensions and a single-sample output;
invalid inputs emit no commands. Mock command checks verify full barriers before
sample reads and after resolve, plus the direct1x path. These validate allocation
and command configuration, not antialiased pixels or native sample positions.

GXM marker/heartbeat checks exercise library-scoped NID dispatch, null arguments,
literal format characters in tags, bounded 63-byte tag reads, and untouched
surface/sync objects. Marker calls emit push/set/pop annotations in Debug logs;
Release builds omit them. There is no Razor capture, GPU timestamp, or marker
stack query. Heartbeat follows the pinned reference's validated no-op behavior
and never signals/waits a rendering or display fence.

Mspace checks use the pinned public-domain dlmalloc backend with ONLY_MSPACES
and no mmap/morecore growth. Four game-required exports create/destroy heaps
and allocate/free inside the caller-owned pool. A serialized registry retains
allocation identities, rejects overlapping pools and ignores invalid/double or
wrong-heap frees. Tests cover bounded capacity, reuse/coalescing, live allocations
at destruction, pool re-creation, guard bytes and concurrent allocation/free.
Handles and allocated storage remain guest pool addresses; registry records
use native metadata allocations. Base alignment currently requires 8 bytes;
firmware edge cases, ARM execution, stats and additional mspace APIs are unverified
or unimplemented. Destroying a heap invalidates all its outstanding allocations;
callers must stop using them before destruction.

Thread signals use one auto-reset native event and one atomic pending bit per
guest thread. A registry read lock protects delivery against record deletion.
The runtime fixture checks retained/duplicate signals, invalid UIDs, timeout
translation and both public/raw wait entry points; the pthread startup fixture
adds 128 actual wait/send round trips and delivery concurrent with deletion.
The host auto-reset event is modeled with atomic state, not Horizon scheduling.
The public SDK documents the single-pending contract. Unknown argument zero is
supported; other values are rejected. Nonzero delay is currently interpreted
as microseconds, bypassed for a pending signal, and counted against the original
timeout deadline. Delay timing, timeout updates, dormant/completed targets and
firmware edge cases still need comparison. Callback waits are not implemented.

Reader/writer lock checks cover simultaneous readers, exclusive writers, recursive
reads and optional recursive writes, FIFO reader batches, priority queues, timeouts
and deletion with blocked readers/writers. Waiters retain the deleted record until
removing themselves, and ownership is tracked by Vita UID. Public create/read/write
and raw/try/unlock/delete NIDs are checked. New readers may join an existing read
lock even with a queued writer; queued grants batch adjacent readers. Mixed-mode
upgrade/downgrade requests are rejected with RW_LOCK_RECURSIVE. This policy avoids
an unsafe ownership conversion; firmware equivalence for those requests and mixed
reader/writer queue ordering is unverified. Callback waits, cancellation, named
open/close, info queries, priority inheritance and owner-death handling are pending.

CPU-affinity queries now retain validated guest creation masks, publish the raw
mask in TLS word 9 and thread-info snapshots, and resolve mask zero to USER_ALL
for the query, following the pinned reference. Dependency startup threads inherit
the parent's configured guest mask. Tests cover explicit/default/self/deleted
UID queries, invalid masks, snapshots, TLS and dependency inheritance.
Native creation also maps guest user-core bits 16..18 to
Horizon application cores 0..2. It queries the host process's allowed core mask,
resolves a default mask to its available user cores, and rejects explicit masks
the host cannot provide. The lowest permitted core is preferred at creation;
the complete native mask is applied before the thread is published or started.
Native query/configuration failures return a guest error, with dormant-thread
cleanup on configuration failure. The raw guest mask remains in TLS/info.
Change-affinity APIs, processor identity and firmware edge cases remain
unverified; this does not claim a measured performance improvement.

Power-tick checks resolve the Processmgr NID and verify one-shot Horizon user
activity reports for DEFAULT, translated native failures, and no native activity
for unsupported selective timer modes or invalid values. DEFAULT maps to
appletReportUserIsActive; it never enables persistent AutoSleepDisabled. Native
idle/screen behavior still needs console observation. Selective suspend/off/dim
ticks and power lock/unlock remain unsupported.

Launch-mode parsing checks absent-file normal execution, explicit normal and
dependencies-only values, LF/CRLF, bounded reads, embedded NULs, extra content,
real file errors and output preservation. Loader tests prove diagnostic startup
order, failed-dependency gating, one-shot invocation and main remaining READY.
The frontend holds diagnostic execution for manual closure even after startup
failure: module-start joins cannot establish that resident workers stopped.
This mode does not make unresolved imports implemented or prove a title boots.

Missing function imports now branch to a bounded pool of compiled native
wrappers. Each records UNSUPPORTED_CALL on its first execution, with library/NID,
import stub and raw caller return address. Missing APIs still return NO_FUNC_NID;
the wrappers preserve the old r1 high-word result, and do not implement unknown
float or aggregate return conventions. The pool has 1024 sites across live images;
exhaustion logs a warning and retains the old immediate error stub. Successful
image closure releases slots, while failed cleanup retains them. Tests cover
concurrent first use, site/owner isolation, reuse, exhaustion, binding instruction
encoding, legacy fallback and cleanup retry. Compiled ARM inspection checks r1
save/restore; native execution remains a hardware test requirement.

report-imports.py separates binding inventory from runtime first-use records.
It accepts both UDP records and persistent media-probe records; repeated records
from the two sources share a library/NID/stub site, not a call counter.
Duplicates are log occurrences, not call counts; only the first caller per
traced import/lifetime is recorded. Missing records do not prove an API was unused.

mp4_input.c tests the public AvPlayer file-callback bridge into the positional
reader. It checks a 64-bit extent and reads crossing 4 GiB, copied callback
tables, partial reads, negative/zero/overreported reads, pointer/extent overflow,
failed open, exactly-once close including close failure, recursive calls, empty
sources and real box iteration. The same source passes ARM32 QEMU with UBSan,
which exercises the callback's aligned uint64 argument and uint64 return.
It is an internal reader adapter; guest MP4 streaming remains unavailable.
See [MP4 ABI evidence](../../docs/mp4-abi.md) before adding guest exports.

mp4_session.c exercises real callback-backed container/sample indexing with an
original generated structural MP4 fixture. Allocation and I/O failures preserve
outputs/cursors and close opened sources. Packet leases retain raw bytes after
file closure, including close failure; custom allocator state remains alive
until the last lease is released. It checks 64-packet/16-MiB bounds, retry after
limits/failures, reset with outstanding packets, malformed sample tables,
fragment rejection and concurrent packet releases racing owner closure.
The fixture contains raw test bytes, not playable codec media. Generate its
header with `python3 tests/host/mp4_session_fixture.py /path/to/mp4_session_fixture.h`
and add that directory to the include path when building this test manually.
Session results are internal enums, not invented Sony MP4 errors; timestamps
remain in media ticks before edit-list mapping. Guest streaming exports are still pending.

guest_memory.c tests mapping/permission walks, range overflow, gaps, ARM/Thumb
entry alignment and bounded string copying at an inaccessible page boundary.
Mapping checks do not pin memory or prove callback signatures. Host integration
uses Linux `/proc/self/maps`; native builds query Horizon memory permissions.

mp4_exports.c resolves the actual OpenFile/CloseFile NIDs, then tests valid,
invalid and stale handles; callback/allocator snapshots; malformed callback
addresses and allocator returns; callback reentry; file/parse/close failures;
16-owner limits; simultaneous callers; ID exhaustion; and the teardown guard.
It also retains an internal packet across guest CloseFile to verify that the
retired allocator owner survives. Private constructor options and exact Sony
error codes remain incompletely verified. MP4 module loading is available in normal mode; unsupported inputs retain their errors.

mp4_box.c tests the allocation-free positional MP4/QuickTime box reader with
owned byte fixtures, nested bounds, extended and UUID headers, skipped media
payloads beyond 4 GiB, truncation, I/O failures, and unchanged outputs on errors.
This is a container parsing primitive, not a demuxer or video decoder. Size-zero
atoms currently follow the top-level-only QuickTime convention documented in
https://developer.apple.com/documentation/quicktime-file-format/atoms .
Container selection and full-box/sample-entry payload interpretation belong to
the demuxer; this reader deliberately does not guess them from arbitrary bytes.

mp4_movie.c tests version 0/1 movie, track and media timing metadata, preserving
distinct movie/media time scales and unknown-duration sentinels. It exercises
two handler types, arbitrary ordering, duplicate/zero IDs, missing headers,
unknown versions/handlers, every positional-read failure, track and traversal
limits, truncation, and failure-atomic outputs. An optional filename argument
prints metadata for independent generated-file/ffprobe comparisons.
The parser does not validate sample tables, apply edits, or claim playable media.
Track dimensions are the original 16.16 display values. Fragmentation is flagged
without inventing durations from unparsed fragments.
Raw media-header duration can differ from ffprobe's presentation duration;
sample timing and edit lists must be processed before scheduling playback.
Field references: https://developer.apple.com/documentation/quicktime-file-format/movie_header_atom
and https://developer.apple.com/documentation/quicktime-file-format/track_header_atom .

mp4_samples.c exercises the nonfragmented streaming sample cursor with owned
fixtures: constant and variable stsz, 4/8/16-bit stz2, stco/co64 (sparse positions
above 4 GiB), changing stsc runs, stts, signed/unsigned ctts, stss/absent sync,
negative PTS, reset/end, missing/external references, malformed totals, and
mdat payload containment. Every open/next read failure preserves output/state.
No media payload is read by the cursor. Index opening bounds table sizes,
checks reference/description indices and totals; sample extents are checked
when emitted. Fixed budgets and unsupported fragments are explicit.

Optional integration check (ffmpeg/ffprobe with libx264/AAC required): build
tests/host/mp4_samples.c with the host sanitizer flags, then run
`python3 tests/host/verify-mp4-samples-files.py --binary /path/to/mp4_samples --output /path/to/private-fixtures`.
It generates original ordinary/faststart/signed-ctts/version1 audio+video and
fragmented files. All samples compare positions, sizes, raw timing, sync flags
and payload SHA256 to ffprobe. Edits are disabled; DTS is explicitly normalized
to zero for comparison because FFmpeg shifts DTS for negative composition
offsets (https://ffmpeg.org/doxygen/8.0/mov_8c_source.html, dts_shift).
This does not validate guest API ABI, codec configuration, edits or decoding.
Sample-table reference: https://developer.apple.com/documentation/quicktime-file-format/using_sample_atoms .

mp4_avc.c checks indexed avc1/avc3 visual descriptions and avcC configuration
arrays, 1/2/4-byte NAL lengths, high-profile extensions, in-band parameters,
duplicates, limits, truncations and positional-read failures. Configuration
parsing validates framing and parameter-set types; actual SPS/PPS interpretation
belongs to the decoder. Annex B conversion validates the complete sample before
writing, checks overlap/capacity, and preserves output/written on failure.
Add `--avc-binary /path/to/mp4_avc` to the optional generated-file verification
command to compare every decoded YUV420 frame's size/hash after extraction and
Annex B conversion to a direct host FFmpeg decode of the source MP4. Generated
testsrc2 frames change over time and include non-macroblock-aligned dimensions.
This verifies extraction/framing with a host decoder, not a Switch decoder.
Configuration reference: https://developer.apple.com/documentation/quicktime-file-format/avc_decoder_configuration_atom .

The optional real AVC provider is tested separately from the ordinary host suite.
Use unmodified FFmpeg 8.0.1 source from https://ffmpeg.org/releases/ffmpeg-8.0.1.tar.xz
(archive SHA256 `05ee0b03119b45c0bdb4df654b96802e909e0a752f72e4fe3794f487229e5a41`).
`sh tools/build-avc-ffmpeg.sh host /path/to/ffmpeg-8.0.1 /path/to/new-host-build`
builds a threadless H.264-only provider with ASan/UBSan. After generating the
owned MP4 fixtures above, run
`python3 tests/host/verify-avc-decoder.py --ffmpeg-source /path/to/ffmpeg-8.0.1 --ffmpeg-build /path/to/new-host-build --fixtures /path/to/private-fixtures --output /path/to/verification`.
This compares all decoded YUV420 bytes to direct FFmpeg, including drain/replay,
reset with held output, capacity guards and concurrent decoder owners. Every
FFmpeg call serializes behind one provider lock; the library has no OS threads.

For experimental native compilation, run the same builder with `switch32` and
`DEVKITPRO` set, then pass `VITA2HOS_AVC_FFMPEG_SOURCE` and
`VITA2HOS_AVC_FFMPEG_BUILD` to CMake. Both paths are required; neither changes the
SDK. The bridge alone uses full-size FFmpeg enums; its interface has fixed-width
fields and the libnx lock TU uses the normal runtime ABI. GNU ld still reports
mixed enum attributes; these warnings are not suppressed. The owned 32x32 native
batch passed on runtime 0bec0f1 (60 records/30 frame checks, process and cleanup 0).
This does not establish full-resolution throughput or game playback. The provider
is optional; enabled builds connect the typed Videodec exports.

`videodec_disabled.c` checks default unavailable initialization and computed
query outputs without a real decoder dependency. `video_frame.c` independently
checks 25,000 color cases against floating-point 601/709/full/limited equations,
odd-size planar/interleaved YUV with padding canaries, RGB packing, capacity,
overlap and integer-overflow errors. YUV ignores the unused RGBA option bytes.

`verify-videodec.py` takes the same four paths as `verify-avc-decoder.py` and
builds actual typed exports with the real sanitized decoder. It feeds owned
Annex B access units including parameter sets, checks stale handles/lifecycle,
guarded memory query/create, invalid format/descriptor overlap, reset and delayed
drain, then compares all planar/interleaved output bytes and RGB values to
independent references in five output formats. Core prototypes come directly
from the pinned SDK (https://docs.vitasdk.org/group__SceVideoDecUser.html).
Flush/Stop/Available extension prototypes follow the pinned Vita3K provider;
they have not been verified against Sony hardware. Unmap-memory Init/Query
remain unavailable because their signatures are not established. Progressive
buffer-0 output is supported; paired-field output and unpopulated VUI timing/
aspect metadata still need implementation. Memory queries reserve aligned YUV
staging/reference space under this HLE; exact hardware allocation sizes are
not claimed. Scalar output conversion and C-only decoding need native profiling.

`tests/hardware/videodec_probe` builds the owned SDK batch and independent media
references. Its actual C source also runs against the real sanitized provider
in `tests/host/videodec_probe.c`; the report verifier checks content, while native
freshness/process/cleanup evidence must be collected separately.

`tools/package-avc-dependencies.py` verifies the pinned unmodified FFmpeg source
archive, exact application Git archive/runtime stamp and LGPL-only configuration,
then bundles licenses/config plus native relink objects/archives. Relinking its
0bec0f1 materials with the original SDK reproduced the full ELF byte-for-byte.
Use `--avc-dependencies` and `--videodec-probe` when packaging a decoder smoke
bundle. The former is bound to the exact runtime NSP hash and commit. Standalone
home-title packaging preserves the source/relink ZIP as an adjacent
`.avc-dependencies.zip` file and carries the notices into `.licenses.txt`.
No console keys, guest game media or SDK installation are copied into it.
Example (paths refer to the native build environment):
`python3 tools/package-avc-dependencies.py --ffmpeg-archive /path/to/ffmpeg-8.0.1.tar.xz --ffmpeg-source /path/to/ffmpeg-source --ffmpeg-build /path/to/ffmpeg-build --runtime-build /path/to/runtime-build --source-archive /path/to/exact-git-archive.tar --sysroot /path/to/native-sysroot --commit FULL_RUNTIME_COMMIT --output /path/to/dependencies.zip`.
The supplied Git archive's embedded commit and the runtime version stamp must
match; output overwrite and source modifications are rejected.

Controller tests use a native pthread sampler driven by controlled timer ticks
and deterministic pad states. Peek returns up to 64 actual cached samples;
ReadBufferPositive waits for a fresh batch and consumes it. Both return newest
first, matching the pinned reference's ordering. A count-one reader consumes
older unrequested records so it cannot build an input backlog. Mode changes
apply to subsequent samples; buffered history is retained. Sampling uses an
independent approximately-60-Hz native waiter, so input does not depend on GPU
presentation completing. Exact firmware cadence/history policy is unverified.

Tests cover timestamps, bounds, mode/stick conversion, ring overrun, competing
readers, non-consuming peeks, blocked-read cancellation, shutdown/restart epochs,
thread create/start/wait/close failures and failed-cleanup retry ownership.
Native sampler cleanup has a one-second join bound and never closes a thread
without proof of exit. The bootstrap uses native process exit if that proof
fails. Extended ports/modes, negative reads, rapid fire and firmware-specific
analog response curves remain unsupported. Analog and analog-wide use the same
normalized native stick range. Host tests do not establish hardware input.
Native thread-close lifetime reference:
https://github.com/switchbrew/libnx/blob/master/nx/source/kernel/thread.c .

Network lifecycle tests model the bootstrap-owned native socket provider and
NIFM service acquisition. They cover host-provider failure, Vita init parameters,
duplicate init, native service failure/retry, single-release ownership, native
connection-state translation, preserved outputs on failures, explicit unsupported
sysmodule loads, and process cleanup. NET module load tracks the available HLE
provider; it does not claim a complete Vita socket/resolver implementation.
The caller pool is validated but not used as Horizon BSD backing memory; native
socket buffers remain bootstrap-owned. Guest termination never closes netlog's
shared native socket device. NET and the separate NP_TROPHY lifecycle provider are loadable; other public module IDs fail
with FATAL and remain unloaded. Unload while NET/NetCtl is active is rejected
rather than invalidating live services; exact firmware unload policy is unverified.
No callbacks, adhoc mode, Vita sockets/resolvers, network info or native connection
requests are implemented here. State queries report native NIFM status, mapping
its connecting states to CONNECTING and preserving output on native failure.
The host tests do not establish successful networking on the Switch.

Thread shutdown tests retain a live pthread worker across attempted quiesce and
finish calls. They check that new create/start operations are blocked, live
thread deletion is rejected, TLS/registry state survives failed cleanup, native
termination is required after the software completion flag, and initialization
resets the shutdown gate. The bootstrap checks quiescence before GPU/TLS/image
cleanup. If workers remain, it logs PROCESS_EXIT_WITH_LIVE_GUEST_THREADS and
calls Horizon ExitProcess directly, leaving shared resources intact for process
reclamation. That native exit branch remains unverified on hardware. This does
not add cooperative cancellation, stop guest workers individually, or claim to
free every unused dormant-thread allocation before the Horizon process ends.

Trophy-library tests cover init/term, allocation failure, reserved-option rejection,
64 owned operation handles, UID isolation across slot reuse and reinitialization,
recorded abort state, concurrent create/abort/destroy, provider load state and
unload rejection while initialized. Trophy init allocates its operation registry;
it does not establish a PSN identity or claim a trophy context exists. Archive-backed contexts and game-icon reads are implemented below; progress,
unlocks and synchronization remain unsupported.
The 64-handle cap, non-null-option rejection and active-provider unload policy
are explicit local limits, not firmware-verified behavior. Abort currently marks
handle state; no asynchronous trophy operation is implemented or cancelled.

Trophy archive tests require OpenSSL development headers and libcrypto on the
host (for example libssl-dev on Ubuntu). The Switch build uses a portable streaming SHA-1 backend; the pinned libnx32
archive exposes declarations but omits the implementation. Host tests compare
that backend with OpenSSL across block/padding boundaries and streamed chunks.
Owned version-2/3 fixtures exercise stream hashing with the embedded digest
zeroed, exact-name lookup, partial reads, empty reads, corrupt payloads,
malformed sizes/counts/strides, unterminated or path-like names, duplicate names,
metadata/data range separation, 64-bit overflow and allocation failure.

The reader borrows immutable bytes and owns only its validated entry index.
It limits archives to 64 MiB / 4096 entries, accepts flat printable ASCII names,
and supports version 2/3 with 64-byte headers/records. Payload aliases are safe
for read-only access and are allowed. No files are extracted or modified.
SHA-1 checks archive integrity; publisher signatures/authenticity are not checked.
This helper backs trophy context creation and game-icon reads.
Layout references: the pinned Vita3K TRP reader and
https://github.com/RPCS3/rpcs3/blob/master/rpcs3/Loader/TRP.h .
The size field at header offset 0x14 is record size, not a general table offset.
A private host run validated the user-owned version-2 archive's SHA-1 and all
107 entry ranges without extracting content or executing guest instructions.
This does not establish trophy-context registration or hardware SHA-1 execution.

Trophy contexts use Vita3K's pinned pugixml (MIT license), initialized with
`git -C external/Vita3K submodule update --init external/pugixml` after fetching
external/Vita3K. The host runner and CI build the same XML adapter with
exceptions/XPath disabled. UTF-8 configuration validation checks one root,
communication identity, bounded/unique IDs, declared groups, grades and hidden
flags; absent gid means base group zero. DTDs, embedded NULs hiding content,
malformed/oversized numeric IDs and allocation failure are rejected without
publishing output.

CreateContext reads only app0:/sce_sys/trophy/NPWRxxxxx_nn/TROPHY.TRP, checks its
SHA-1 and metadata identity, and publishes a unique UID after successful parsing.
Failures preserve caller output and release pending bytes/indexes. Contexts are
bounded to eight and 128 MiB total archive bytes. Destroy/term/process finish
release owned data. GetGameIcon requires a valid non-aborted operation handle,
supports size query, and copies exact archive bytes. A too-small buffer returns
INSUFFICIENT_BUFFER and the required size without copying; this local policy has
not been verified against firmware. Only zero context options, explicit NPWR
communication IDs and non-null signature pointers are supported. Publisher
signature authenticity is not checked; this offline resource context establishes
neither a PSN identity nor entitlement. No progress files, trophy unlocks or
synchronization are fabricated or written.

Owned context fixtures cover missing/corrupt archives, invalid configuration,
identity mismatch, allocation failure, duplicate/stale IDs, pool exhaustion,
icon size/query/copy/abort and full teardown. A private host run created a context
from the real archive: 84 trophies, four extra groups, and an 80429-byte game
icon. No files were modified and no guest instructions executed. ARM context
creation, progress APIs and game rendering still require hardware evidence.

Display-state tests use real pthread condition variables with controlled presenter
ticks. They verify next-vblank and last-set-relative waits, spurious-wake loops,
multiple waiters, ticks without a framebuffer, coherent framebuffer snapshots,
and shutdown/restart generations. GPU presentation, actual refresh timing and
firmware behavior are not simulated. The presenter supplies approximate 60 Hz
ticks when no framebuffer is available and presentation-driven ticks otherwise;
GPU stalls can still delay these ticks. Immediate versus next-frame application
and clearing the visible output when the framebuffer is disabled remain outside
this synchronization change.

Process-exit coordination tests retain a live main guest thread while a worker
signals process exit. The host main-entry wait returns after a bounded native
join (100 ms grace) or a native join error, preserving the process status and
thread/TLS ownership. Quiescence still rejects teardown until the test explicitly
releases and joins the worker and main threads. A normally terminating main is
also joined and deleted. These host tests exercise the bootstrap precondition;
they do not simulate Horizon whole-process termination.

Network host checks also call all six byte-order exports before initialization,
checking literal wire bytes, unsigned boundaries, round trips and NID dispatch.
These pure functions do not provide sockets, online authentication or callbacks.

First-use missing-import records also capture raw r0-r3 bit patterns before
logging. No guest pointers are dereferenced, stack arguments are not inspected,
and register values are not interpreted as typed parameters. Reports retain
optional first_argument_registers for new logs and accept older records without
them. Unknown API return behavior remains the same (error r0, preserved r1).

Ring-buffer bounds tests cover interior spans, exact allocation ends, oversized
reservations, wraparound and integer-overflow boundaries. GXM context creation
now carries suballocation offsets into command and uniform memory addresses.
These host checks do not simulate deko3d or prove commercial-title rendering.

Savedata slot storage is an internal backend, not an AppUtil implementation.
The caller must supply an existing title-scoped directory and serialize access.
Records contain a version marker, the fixed 0x34c-byte SDK metadata payload and
an integrity digest; this is a vita2hos format, not Sony savedata encryption or
publisher authentication. Reads preserve outputs on malformed/truncated records.
Writes use exclusive staging, checked writes and fsync before rename. Tests
reopen records and inject write/flush/rename failures to check preservation.
A stale staging file returns EBUSY and is retained for explicit recovery.
Filesystem rename and power-loss guarantees still require Switch validation;
parent-directory durability is not established. No savedata mount, title identity,
file payload API, quota calculation, or SDK success is supplied by this backend.

Savedata identity parsing uses bounded PSF tables and UTF-8 string records,
requires a nine-character TITLE_ID, and honors INSTALL_DIR_SAVEDATA when present.
Directory identifiers permit only ASCII letters, digits, underscore and hyphen;
malformed overrides are rejected instead of silently falling back to TITLE_ID.
Tests cover truncation, duplicates, traversal, format and bounds failures, while
preserving caller output. The optional host-test filename argument reads a
private PARAM.SFO without modifying it. No save directory or mount is created.

AppUtil now exports initialization/shutdown and the four slot metadata operations.
Init reads app0:/sce_sys/param.sfo and creates /vita2hos/savedata/<declared-directory>
on the host filesystem. The service serializes operations and preserves stored
records across shutdown; bootstrap cleanup resets service state after guests stop.
Missing metadata/directories, missing/duplicate slots and unsupported explicit
mount-point arguments return errors. Only the default single-user storage context
is supported. Tests use a temporary root and owned SFO data, never the Switch.
Quotas, slot search, custom mounts,
boot-parameter synthesis remain unimplemented.
Do not infer a complete savedata service or successful game startup from slot tests.

AppUtil DataSave now supports up to 1024 sequential file/directory items, optional
slot upsert after file success, offset writes and mode-1 truncate/extend. It accepts
relative paths or savedata0:/ paths inside its root, rejecting traversal, alternate
devices, symlinks, FAT trailing-dot/space aliases and internal metadata prefixes
(case insensitive). Callers must retain input buffers and exclusive filesystem
ownership during calls; host path checks do not eliminate external rename races.
The whole batch is validated first, but completed writes are not rolled back on
later failure. Required-size output is zeroed only on success and preserved on
failure; accurate shortage/quota reporting is not implemented. Tests verify disk
bytes, truncation, invalid-batch nonmutation, symlink denial and ENOSPC propagation.
Removal and quota/search remain incomplete; Switch filesystem behavior is still unverified.

Generic file I/O now dispatches savedata0: through AppUtil's active resolver.
The static callback is published/revoked atomically and rechecks readiness under
AppUtil's mutex, without a registry lock across service calls. Paths are copied
into the caller's native buffer and use the same validation as DataSave. Root
access supports directory listing. Shutdown revokes new path resolutions; existing
file descriptors retain native ownership until closed. The integration test writes
through AppUtil, reads through sceIoOpen/Read, and checks revocation plus retained
open-handle access. Filesystem mutation races with external actors are not covered.

Slot replacement first attempts normal rename. On EEXIST during an update, it
moves the old record to a reserved .bak name, promotes the flushed temporary file,
and removes the backup only after promotion. Failed promotion attempts rollback.
If rollback fails, reads may recover the validated old record from .bak while
updates/deletes return EBUSY until explicit recovery. This is not an atomic rename
or a power-loss guarantee. Tests emulate no-overwrite rename, promotion failure
and rollback failure, checking record readability and blocked destructive changes.
Upstream fsdev rename handling was reviewed at
https://github.com/switchbrew/libnx/blob/master/nx/source/runtime/devices/fs_dev.c ;
the exact installed backend and physical SD behavior still require the owned probe.

APPUTIL sysmodule load/query/unload now tracks the compiled provider. Loading
does not initialize storage or establish a mount. Unload rejects an initialized
AppUtil service; shutdown permits unload. Host integration covers these states.

DataSave snapshots supplied slot metadata and obtains a UTC modifiedTime from
SceRtc before file operations. Clock failure stops before writes. Caller timestamp
fields change only after the metadata record commits; failed commits leave them
and required-size output unchanged. Tests use a fixed UTC clock, persist/reopen the
timestamp, and cover clock and staged-record failures. Physical device clock
accuracy and commercial-title timestamp behavior remain unverified.

Texture binding checks cover independent fragment/vertex descriptor snapshots,
all 16 units per stage, rebinding and non-mutating invalid input rejection.
They do not exercise GPU sampling; vertex-stage hardware validation is pending.

Vertex format checks cover all eleven guest formats and component counts1..4,
including untyped32-bit integer fetch and numeric float conversion for raw
U8/S8/U16/S16 shader inputs. Invalid formats/counts/pointers preserve outputs. Shader
metadata checks cover integer/raw-register inputs, stripped float fallback,
unused attributes and failure output preservation.
Input metadata also supplies declaration locations, with hint-list locations for
stripped shaders and an unused marker for unmatched registers. Native attribute
state tests cover reordered inputs, sparse locations, unused fixed slots,
duplicate/out-of-range locations, empty programs and failure output preservation.
Register-format checks cover unsigned bit fetch at shader-declared byte/halfword/
word widths, normalization bypass, array expansion and offsets, partial final
vectors, overlapping locations, bounded capacity and offset overflow. Metadata
checks include zero and overflowing array sizes with output preservation.
Non-register arrays preserve guest formats/component counts while expanding one
native location per element. Checks cover all eleven formats at widths1..4,
tightly packed element offsets, normalization/numeric conversion, collisions,
capacity/offset limits and failure preservation. GPU fetch still needs hardware
verification.


Native guest-thread stacks reserve at least 1 MiB for shared guest and native
HLE execution, preserving larger guest requests. The game reached a stack guard
in SPIRV-Cross float formatting on a roughly 64 KiB native worker stack; this
headroom addresses that observed failure, without claiming a proven maximum
compiler stack requirement. Thread-info reports the actual native backing size.
Tests cover small/default/large requests, rejection before native allocation for
zero or alignment-overflow sizes, and unchanged module-start/affinity ownership.
The additional backing consumes memory per guest thread; shader work has not
been moved to a separate native stack.


Converted texture images are packed through CPU-cached staging and explicitly
flushed before publication to GPU commands. Host staging tests model distinct
CPU and GPU views: they verify visible pixels, row padding, Morton/tiled/BC
layout, and immutable snapshots after source mutation. An isolated no-flush
counterfactual fails the GPU-byte comparison. Flush, mapping, packing and
allocation failures leave the output null, preserve the existing staging list
and release temporary storage. Descriptor-data and GPU-only allocations retain
their previous policies. Native cache-operation correctness and performance
still require hardware verification; host coherence is a model.


NGS now has an owned silent backend with typed public ABI declarations. The
`ngs` fixture exercises all25 exports, isolated system/rack/voice identities,
parameter borrowing and EQ writes through offset0x54, atomic parameter streams,
bounded state queries, routing, stale handles and allocation-failure rollback.
It runs under ASan/UBSan; native32 structure assertions and the owned hardware
probe supply separate ABI coverage. Silence, synthetic progress and unsupported
asynchronous callbacks do not establish DSP or audio fidelity.

The `audio_out` fixture uses a fake monotonic clock to verify independent port
queues, sample-interval pacing, null-buffer drains, validation and retirement.
No real sleeps are required by this host test. Trophy unlock persistence is
also built with pattern initialization so unused identity bytes cannot happen
to look correct on an otherwise zero-filled stack.

The `gxm_texture_packing` fixture compares swizzled output against an independent
bit-by-bit Morton oracle for 3,157 layouts, including rectangular power-of-two
textures, arbitrary odd dimensions, 1/2/4/8-byte texels and BC1/2/3 blocks.
The cases include maximum 4096-wide/tall textures and rectangular tails.
Sources and destinations are deliberately unaligned; row padding and allocation
guards must remain correct. Constant-size copies remove variable-size memcpy
calls from common swizzled inner loops; a masked coordinate increment replaces
per-texel bit spreading while the independent oracle checks its carries. Host timing does not establish native
conversion speed or gameplay FPS.

Controller diagnostics are enabled only when `/vita2hos/ctrl-trace.enabled` exists
at controller initialization. They report native connection/button samples and
samples actually delivered by guest read/peek calls as distinct events. Native
heartbeats include guest poll counts every 30 seconds; button/connection edges
and delivered-button changes report immediately, within a shared 512-record
budget. The host fixture verifies opt-in behavior, connection and Cross mapping,
actual delivery, heartbeat counters, the budget, continued input after the budget
and reset on shutdown/reinitialization. Missing hardware records remain unknown;
these diagnostics do not prove input reached any specific game state.

The media probe is explicit: `/vita2hos/media-probe.enabled` is sampled once
per sysmodule lifecycle and enables logging only. MP4 loads normally with the
flag absent, with all 21 implemented exports resolving. Tests cover repeated
load, loaded/unloaded state, second unload and lifecycle reset, and verify that
the default path creates no report. Missing-import diagnostics retain their
unsupported result and raw argument contracts. At most 256 call/module records
per lifecycle (512 bytes each) are appended to `media-probe.txt`; report I/O is
best effort and cannot change API results. The fixture also covers first-use
suppression, concurrent record budgeting and failed report I/O.

Controller trace guest-poll counts cover valid positive read/peek requests;
invalid arguments are rejected before this counter. A frozen counter alone
cannot rule out invalid requests or other APIs.

The media fixture verifies invalid path/callback inputs return a zero OpenFile
handle with the seven-word signature and untouched guards. Valid-path Open/Close
behavior is tested separately. The SDK caller checks only for zero, so generic
negative errors must never be returned as failed-open handles. Remaining MP4
streaming/layout/time contracts are recorded in the ABI evidence document.

The MP4 SPS fixture independently writes baseline/high-profile syntax, scaling
lists, HRD and escaped bytes, checks crop/SAR/timing fields, and rejects every
byte truncation without partial output. Metadata export tests cover both
layouts, container/DSI priority, language expansion, partial mappings, callback
reentry, untouched gaps and non-consuming queries. The movie fixture checks
packed language in both mdhd versions. Provider and ffprobe crosschecks are
separate private validation; neither establishes Switch playback or frame rate.

Indexed MP4 navigation tests compare each indexed preview and all four sync
directions against independent sequential sample enumeration across compact
size formats, wide offsets, signed composition times and missing sync tables.
Every metadata-read failure must preserve outputs. Multi-track transaction
tests use real two/32-track structural metadata, exercise callback reentry and
request-array mutation, preserve both cursors and cached previews on every
injected I/O failure, and retain held packet data after reposition and close.

MP4 reference-export fixtures use original structural configuration and dummy
NAL payloads, not playable codec media. They check dispatcher NIDs, keyframe
selection, sample-zero prefix repetition, non-consuming cursors, last-enabled
video, pending ordinary-retry replacement, and guard bytes. Every I/O failure
in both one- and two-track reference operations must preserve caller records,
cursors, cached previews, last output and buffer budget. Allocation/range
failures and callback close attempts are also covered. Indexed packet leases
preserve cursor/cache state through failures and retain data after Close;
the shared 64-object limit is checked without consuming a sample.

MP4 JumpPTS tests cover its NID and ARM register-word alignment, last-enabled
video and one-run audio selection, zero-target resets, rejected seeks at EOF,
and prefix refresh. Each metadata-read failure must preserve both stream
cursors, cached previews, pending packets, last record and bootstrap flags;
no payload is read by JumpPTS. Tests also distinguish the provider's -2 EOF
reset side effect from rollback on an added on-demand I/O failure. Timing-only
queries and cursor walks are checked against full sequential sample metadata
across size formats and signed composition offsets; reader instrumentation
rejects all chunk/size/payload reads, and every failing read preserves outputs.


mp4_input_control.c tests the optional 64-KiB owner-thread read cache, including
small-read callback reduction, cross-window and >4-GiB offsets, final windows,
65535/65536 thresholds, HTTP(S) bypass, pause/drain, resume, stop retaining ready
bytes and no restart. Short reads, failed fills/retry, callback-triggered pause
and stop, and concurrent stop with a blocked callback run under sanitizers.
mp4_exports.c checks all three raw-NID reader controls, prepared guards, stale
handles, unit/cursor preservation, callback reentrancy, and lifetime protection
while I/O is operating. Fault injection uses public bypass to reach every read.
Neither these tests nor complete export registration establish Switch playback.


Enabled-track MP4 checks distinguish tkhd bit zero from all other flags, compact
source-order indices and omit disabled invalid media before table validation.
Movie tests cover v0/v1, missing tkhd, retained-track bounds and every-read output
preservation. Session tests retain original IDs while renumbering packet tracks,
exercise original tracks 2/32 as compact tracks 0/1 and keep leases after close.
Guest tests exercise 32 flag combinations, empty-selection Start failure,
invalid index rejection, unit/reference/seek calls through compact indices and
an invalid disabled media header. Generic all-track parsing remains covered.


The MP4-to-AVC integration probe builds original six-frame 32x32 B-frame media
and independent decoded YUV/clock references. Its guest calls 14 real MP4 and
8 video exports, checks every decoded pixel and output timestamp, and exercises
cached reset, direct-read reset, resumed seek, forward-reference EOF, backward
reference preservation, decoder draining and complete allocator/file cleanup.
All three cycles decode six frames. The strict report verifier expects 121
PASS records and 18 frame checks. Native execution on Switch runtime 30ead67
produced a fresh report identical to the host source model, guest/process exit
zero, cleanup zero and HOME/A Start; originals were restored by exact readback.
This is headless decoded-pixel verification, not displayed video, audio output,
game playback or a frame-rate measurement.

Reproduce the host check with:

```
python3 tests/host/verify-mp4-decode-probe.py --ffmpeg-source SOURCE --ffmpeg-build SANITIZED_HOST_BUILD --output OUTPUT
```

The native guest builder is tests/hardware/mp4_decode_probe/build.py with
--sdk and --output. It validates the guest format and every library/NID import;
it never installs or launches. Verify a retrieved report with its verify.py.


Bounded media diagnostics have additional stress coverage: hundreds of MP4
success/EOF/failure calls retain identical payload/output semantics while
producing 25 trace records (five unit records, including first failure).
Two EOF records are permitted inside the initial four-call sample. Two hundred
successful video memory queries followed by two hundred failures produce only
five API records and preserve failed-call outputs. Host/ARM32 checks cover
these bounds; the independent pixel/PTS pipeline and four-fixture decoder
checks also run with the instrumented providers.

Texture upload cache: gxm_texture_cache checks exact contents of unaligned mutable sources, every mip layout/offset and source gap; per-context isolation; 1,000 unchanged lookups without new GPU storage; allocation-failure fallback; count/byte pressure; and transfer of evicted pending GPU blocks to scene retirement without premature destruction. The renderer caches only copied uploads, preserving direct guest-memory images. Cache accounting includes snapshots, metadata and GPU blocks (32 MiB / 64 entries per context). Inspired by ZCode bc4c041, with separate persistent ownership and exact byte comparison.

Provider discovery regressions: guest parsing stops at the first complete movie, ignores unrelated trailing bytes, and validates sample tables against the reader extent without a second mdat scan. Movie/sample/session/export checks cover invalid tails, duplicate movies, trailing fragments, media-tag changes, over-4-GiB containing readers, refusal of post-metadata reads, unchanged first packet, malformed tables, overflow, out-of-reader extents and retained generic strict parsing. Original-provider owned-clip facts are documented in docs/mp4-abi.md; no proprietary bytes are included.

The GXP compiled cache runs before GLSL translation for self-contained programs
within known Sysmem allocations. Exact identities contain all declared GXP bytes,
all vertex hint fields and the shader name; stage and a build-derived revision
are validated separately. Reflection is recomputed normally. Unknown or oversized
spans, OOM and cache errors retain the existing translation/compilation path.
The separate /vita2hos/gxp-cache uses the existing atomic .vsc record engine with
its own lock, 128 MiB / 16384-entry budget and owned-file accounting, leaving the
GLSL compiler cache and backend revision unchanged. Shader-dump modes and the
uam-pending.enabled diagnostic bypass the shortcut. Cache hits still allocate
independent CPU/GPU storage and use ordinary code upload/retirement.

Tests cover every GXP/hint byte, names, relocated and unaligned inputs, guard
pages, limits, OOM, exact stage/revision matching, independent returned buffers,
corruption, concurrent atomic writes, diagnostics, storage failures, capacity
and isolation from the original GLSL cache. Revision checks exercise actual
dependency/source/backend changes, path independence and missing-input failure.
The build revision fingerprints compiled shader/gxm/SPIRV/glslang/Cross/fmt
archives, adapter/key/render code and the existing UAM backend revision.
GXM_SHADER_TIMING separates gxp_cache_us and gxp_cache_hit from glsl_us/uam_us.
These checks do not establish native startup time or gameplay FPS.
