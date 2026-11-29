# MP4 guest ABI evidence

This is an implementation ledger, not a complete Sony ABI specification.
The streaming box/movie/sample/AVC readers and native video decoder already
exist. The remaining guest-facing MP4 interface needs independent verification.

Current module availability is independent of `/vita2hos/media-probe.enabled`.
`SCE_SYSMODULE_MP4` loads through the shared HLE implementation in normal mode;
the flag enables bounded diagnostics only. The chronological checkpoints below
retain earlier gate decisions as historical evidence. They do not describe the
current loading policy. A successful load does not establish complete private
worker/workspace conformance, audio playback, display integration or support
for every media format; unsupported operations and inputs retain their errors.

## Evidence and limits

Read-only Thumb disassembly of the available statically linked SDK caller was
bound to ELF SHA256
`061c0a2e7c248ad84bcbb4dcaff8801be817a7151ab089f741cbae0955850ad6`.
Addresses below identify that SDK caller, not hardcoded runtime behavior. The
runtime must implement the shared API for all callers. No game bytes, assembly
listing, title checks or media skips are included here.

The private scan found 20 direct callsites to 19 library-scoped imports in
library `0x8feacabd`. It excludes indirect calls and does not establish behavior
inside the original MP4 provider. Linear Capstone disassembly is static evidence,
not an observed invocation, CFG proof, or REA Evidence. The previously attempted
Windows REA/Ghidra provider rejects ARM ELF; that unchanged attempt was not repeated.

Public corroboration, each pinned to the inspected revision:

- [VitaSDK callback types](../external/vita-headers/include/psp2/avplayer.h):
  file callbacks are `{object, open, close, readOffset, size}`; read takes a
  64-bit offset and size returns 64 bits. The complete table is 20 bytes on ARM32.
- [VitaSharp MP4](https://github.com/guilhermerochas/VitaSharp/blob/1983f9dddad6af41b6d7963e0e9f5567a5da202c/src/VitaSharp.Core/Hle/Modules/Mp4.cs)
  and [ScarletNX MP4 declarations](https://github.com/scarletnx/ScarletNX/blob/972773b3784386dcdf6b2948bd784ac35bdd1a7e/src/vita/hle/mp4.hook)
  describe working assumptions. They disagree on unit flags, stream layouts,
  enable/data argument counts and time conversion details. Their implementations
  are not copied, and these claims alone are insufficient to fix an ABI.

## Independently observed caller contracts

| Import/NID | Caller observations | Still unproven |
| --- | --- | --- |
| OpenFile `05474af0` | `8153b80a` supplies four register words and three stack words. R0 is the path; R1 points to a 20-byte callback table; R2 points to a separate 12-byte allocation table. R0 result is stored as a handle; only zero is failure. | Exact roles/constraints of work words and flags; provider allocation policy and failure codes. |
| StartFileStreaming `30e49e4d` | `8153b876` supplies handle, stream-count output, and an output later loaded with LDRD. Negative result is failure. | Duration unit, output atomicity and state transitions inside the provider. |
| CloseFile `920623c8` | `8153b8d6` supplies the handle; negative result is logged. | Buffer ownership and post-close behavior. |
| ReleaseBuffer `7b4832fe` | `8153b8fc` is called **after CloseFile**, with the same saved handle and pointer to the retained unit record. | Provider evidence below resolves the three-word clear; unit-read variants still determine data lifetime. |
| Unnamed `d5b26179` | `8153b93a` supplies handle, index and a caller-zeroed 0x140-byte stack buffer. See fields below. | Actual provider write extent; relation to named GetStreamInfo `8be0e3d3`. |
| EnableStream `609e57ad` | `8153ba7c` passes handle/index/R2=1; `8153ba9e` passes handle/index/R2=0. | Invalid-index/error/state policy. A two-argument success stub loses disable semantics. |
| Reset `40351e1a` | `8153bab4` forwards the handle. | Seek/reset effects on held buffers and enabled streams. |
| GetNextUnit `20a01112`, 2Ref `32a15788`, 3Ref `40c64dc0` | `8153baec/bafc/bb08` select among the three and pass handle plus a unit buffer. Negative result takes the error path; nonnegative results proceed. | Reference ownership differences, end-of-stream behavior and mutation rules. |
| GetNextUnitData `d092a066` | `8153bb64` loads the handle and forwards the other argument registers. | Actual argument count, capacity rules and return convention. Do not infer a two-argument prototype from this wrapper alone. |
| JumpPTS `96676ba0` | `8153bb82` forwards handle in R0 and a 64-bit value in R2/R3. | Time unit. R1 can simply be the AAPCS alignment hole before a uint64 argument; it is not proof of a formal unused parameter. |
| PTSToTime `a7c09746`, TimeToPTS `6b69f900` | `8153bb8e/bb9a` move R2/R3 into R0/R1 before calling. | Raw unsigned arithmetic is resolved by the provider evidence below. Do not infer inverse conversions or universal application time units from names. |

The five other unnamed imports forward a handle, with remaining arguments
insufficiently established. Their presence is not justification for returning
success without the requested effect.

## Observed records

The OpenFile caller allocates **12 bytes** for `{object, allocate, deallocate}`
and copies those three words from its memory-replacement configuration at
`8153b7b8..b7ce`. This is not the complete 20-byte public AvPlayer memory
replacement struct, which additionally contains texture allocation callbacks.
The file callback table is separately built at `8153b73e..b786` with defaults
for missing open/close/read/size callbacks. Merely opening the pathname directly
would bypass archive-backed callback sources.

The consumer of unnamed stream-info `d5b26179` uses:

- Common +0 type, +4 codec; language bytes at +0x38..0x3b.
- Video +8/+0xc dimensions, +0x10/+0x14 narrowed to 16 bits,
  +0x18/+0x1c narrowed to bytes, +0x20 a word and +0x30 a 64-bit value.
- Audio +8 a word and +0x1c narrowed to 16 bits. It does not use the named
  stream-info layout claimed by another public implementation.

The retained unit begins at SDK object +0x28. At `8153bb32..bb5a` its consumer
loads +8 as size, +0x10/+0x18 as 64-bit timestamps, +0x28 as a boolean-tested
word, +0x2c as the stream/index word (low byte copied), and +0x30 as a flag byte.
These caller-only observations did not establish the boolean/flag meanings;
the provider-backed unit section below resolves the supported-path fields.
Placing the stream-type enum at +0x30 contradicts this caller's use.

## Implemented input boundary

`Mp4Input` connects the public file callback types to `Mp4Reader` without
guessing guest MP4 structures or errors. It copies the callback table, retains
one successful open, preserves 64-bit size/offsets, joins short positive reads,
rejects zero/negative/overreported reads, checks ranges before invoking a
callback, prevents recursive operations, and closes once even when close fails.
It reads metadata/payload ranges on demand, without loading the whole movie.
The owner is thread-confined and immovable; its reader expires on close.

OpenFile, StartFileStreaming and CloseFile use the input/session implementation
through their library-scoped imports. OpenFile returns a nonzero monotonic
handle after opening/sizing the source, and zero on failure. Container and
sample-table parsing occurs at Start, rather than incorrectly rejecting an
opened source before the caller requests metadata preparation. File callback tables
and their executable entry points are checked before use; NULL file callbacks
use the existing guest file-I/O implementation. The allocator table is copied,
and returned blocks require readable/writable mapped storage before initialization.
These checks are mapping snapshots: callers must retain mappings and allocator
cookies through the last use, including outstanding packet release.

The four private constructor words are retained, but scratch-pool, worker
priority and logging-option semantics are not established/applied. CloseFile
uses zero success / negative failure; exact Sony private errors remain unknown.
These are partial exports, not a complete MP4 implementation. Normal sysmodule
loading remains fatal until streaming and the other required contracts exist.

`Mp4Session` now composes that adapter with movie and sample-table validation.
It uses the three-field allocator shape, rolls back failed opens, and provides
per-track raw indexed packets. Failed reads and resource limits do not advance
the cursor. Leases retain packet bytes and allocator state after I/O closure;
their release can run concurrently with owner closure. The owner API itself is
serialized by its caller and rejects recursive operations during callbacks.
There are limits of 64 held packets and 16 MiB of held payload per session.
These are internal ownership primitives: they do not define guest handles,
packet layouts/flags, inter-stream ordering, Annex B conversion or edit/time
mapping, nor do they claim that every indexed track has a supported codec.

The guest registry has 16 live-or-retired file owners, with no reused positive
IDs in a native process. Reservations, publishing and close transitions are
locked; guest callbacks run outside the registry lock. Heap-backed owners and
their copied allocator state survive slot retirement while packet allocations
remain. The host teardown guard refuses live owners/reservations/leases. After
guest threads stop, main exits the native process on that failure rather than
calling guest close/free callbacks from a host thread without guest TLS.


The owned Switch Open/Close batch on runtime 50b37bb passed all 23 checks,
including default I/O, callback reentry, uint64 size/read offsets above 4 GiB,
allocator guards and rollback, failed close and the 16-owner limit. The separate
retained-handle case reached the native guard without guest callbacks, but its
raw ExitProcess SVC caused a software-error dialog. Guarded native exits now
use libnx's applet exit continuation before the fallback SVC; this skips guest
teardown and libc destructors while allowing AM to close the title. The owned
probe must verify both the marker and an error-free return to HOME.

Runtime 69023c1 repeated the 23-check normal batch with process/launch/cleanup
zero and HOME/A Start. Two retained-handle runs reached the MP4 guard and applet
exit continuation, then returned directly to HOME without an error dialog or
ordinary load_process_close. The second keeps the diagnostic report descriptor
open until process termination, so unexpected guest close/free callbacks can
still append FAIL records. All three records passed. Original payloads and
settings were restored by readback; shader cache was preserved. These tests
exercise the owned guest ABI and implementation, not Sony provider equivalence
or video playback. Other retained-resource guards share the helper but were
not independently triggered in these runs.


## Retained codec configuration

The internal session API now copies avcC or MPEG-4 audio DecoderSpecificInfo
into an independently retained configuration object. It validates the one-based
sample-description index, preserves sample cursors, uses the copied allocator
and shares the 64-object / 16-MiB payload budget with media packets. Configs
survive successful or failed file closure and can be released concurrently.
A reentrant CloseFile that encounters a busy session preserves its live handle
so that an actual close remains possible after the callback returns.

The audio reader accepts version-zero ISO mp4a entries and bounded ES (03),
DecoderConfig (04) and optional DecoderSpecificInfo (05) descriptors. It handles
1–4-byte descriptor lengths and the optional ES dependency/URL/OCR fields,
checks each nested parent, rejects duplicate known descriptors and caps the
ESDS payload at 1 MiB / 65536 descriptors. Unknown descriptors stay within their
parent; QuickTime version 1/2, wave nesting and encrypted entries are unsupported.
Its extraction shape is corroborated by the pinned
[FFmpeg 8.0.1 ISO media parser](https://github.com/FFmpeg/FFmpeg/blob/n8.0.1/libavformat/isom.c).
No FFmpeg parsing implementation was copied.

AudioSpecificConfig is retained verbatim, without interpreting its effective
channels/rate, object type extensions, SBR or program configuration. Container
audio fields are not a decoder support promise. In particular, object type 40
is MPEG-4 audio, which also covers formats other than AAC. MPEG audio entries
without DecoderSpecificInfo retain an empty config and their object-type metadata.

Focused host ASan/UBSan/Werror and ARM32 QEMU UBSan checks cover malformed lengths,
parent boundaries, short-read failures, output preservation, callback reentry,
allocation failure/alignment, shared count/byte limits and concurrent release
across failed close. Generated mono 44.1-kHz AAC, stereo 48-kHz AAC and combined
H.264/AAC files compare every retained configuration byte after session closure
with ffprobe extradata. This is host integration evidence, not Switch execution,
private Sony structure conformance or native AAC decoding. No new guest
streaming exports or normal MP4 sysmodule availability are enabled by this change.


## ISO timeline and indexed decode-time seek

Internal timing now distinguishes movie ticks from track media ticks. Checked
integer rescaling provides mathematical FLOOR/CEIL for signed and unsigned
64-bit values with nonzero 32-bit scales, including INT64_MIN. It uses no
floating point or compiler-specific 128-bit native type. A small 96-bit fallback
handles a negative edit offset whose oversized intermediate cancels against a
large movie origin. Failure preserves the caller's output.

The bounded v0/v1 edit reader preserves empty edits, zero-duration entries,
repeated media intervals and ISO dwell edits. Movie selection uses half-open
intervals. Media-to-movie conversion takes an explicit edit index and retains
signed preroll instead of clipping it; dwell has no unique inverse. Missing
edits use identity mapping and the track duration. Rates other than 0/1, more
than 64 edits, malformed/duplicate lists and overflowing duration totals fail
explicitly. The session exposes a copied timeline without consuming samples.
See Apple's [encoder-delay timing explanation](https://developer.apple.com/documentation/quicktime-file-format/using_track_structures_to_represent_encode_delay_explictly)
and the ISO [edit-list amendment](https://cdn.standards.iteh.ai/samples/75506/23dfb25cd5994763b503c63f82ebf602/ISO-IEC-FDIS-14496-12-DAmd-1.pdf)
for the separate time scales and ISO dwell meaning. These ISO units do not
establish private Sony PTSToTime, TimeToPTS or JumpPTS conventions.

The sample/session seek API deliberately accepts media DTS. It locates a decode
interval through stts runs, optionally binary-searches a preceding stss sync
sample, reconstructs chunk/composition state and batches size-prefix reads
within that chunk. It previews/validates the selected sample without consuming
it; only a successful seek publishes the new cursor. Retained packet/config
owners remain valid. This is not a PTS seek, full decoder recovery policy or
edit-aware multi-track seek. Table-run scans and variable-size prefix sums are
still bounded work; no persistent seek index/cache is allocated.

Tests compare 3200 Python arbitrary-precision vectors and an explicit oversized
cancellation case; inject every parser/seek read failure; exercise gaps, dwell,
repeats, signed composition offsets, co64 and all five sample-size forms.
Batched odd-nibble and multi-batch prefixes are checked against linear reads.
The structural 4194304-sample constant-size case reaches its final sample in
11 metadata reads without accessing media payloads. This is a metadata-work
measurement, not a Switch/gameplay performance result.

Generated ordinary, faststart, signed-ctts and 64-bit-edit H.264/AAC files compare
every movie PTS floor/ceil with rescaled ffprobe presentation PTS, including
negative AAC preroll; every raw sample also seeks/rereads identically. The
existing sample verifier independently compares offsets, sizes, raw timing,
flags and payload hashes. No new private guest export, normal MP4 availability
or native playback claim follows from these host tests.


## Provider-backed exports (local firmware observation)

A local installed Vita3K firmware module supplies library `8feacabd` with 21
function exports. Its original SELF SHA256 is
`79c81102d0099b12054c278da844f1caa951eb72fa30c2932bd83f9542b50c86`; the
private unpacked ELF SHA256 is
`280084b64d3f296af618b2d127a307a02d8bb6a2d94af899c30b686a32d1ded6`.
The existing offline Vita3K-derived firmware-copy helper produced an analysis
copy. No original was modified or started, and no firmware bytes or pseudocode
are distributed here.

REA 6.8.0 / Ghidra 12.1.4 now runs under WSL with a privately extracted JDK21
and verified Linux Node24. Windows P0 still rejects ARM ELF. The original
large SDK ELF analysis reached its 600-second startup bound and closed; it
was not retried unchanged. A separate exact-byte SDK window with explicitly
declared Thumb entry hints produced scoped caller dossiers. The provider
analysis view preserves all load-segment bytes and declared addresses, adds
symbols from the real export table and selects an exported entry. Its ELF
container metadata is an analysis adaptation, not an original executable
identity. Full inline Evidence and derivation/hash manifests stay private. Some larger
function dossiers extend through an unmodeled stack-check failure into adjacent
code; their inferred prototypes and complete pseudocode are not a specification.
The short export bodies below are checked directly, and the raw time results
have independent bounded emulation evidence.

The following raw contracts are implemented in the shared NID dispatcher:

| Export | Observed contract | Evidence |
| --- | --- | --- |
| ReleaseBuffer `7b4832fe` | Ignores the handle, clears exactly the first 12 bytes of the record, performs no deallocation. Compatible with a stale handle after close. The HLE additionally rejects unwritable/partial mappings without a partial clear. | `ev_fa2a6421db52143cb223e6a00d1931a5636833141b1e14d109bde263fa2aac5b` |
| PTSToTime `a7c09746` | Raw unsigned R0/R1 input/output: `value / 90000`. | `ev_d3463997fdf5e885cab2cf8d11c0db50da4ba1900050fe9f03fdea2b37dfaca1` |
| TimeToPTS `6b69f900` | Raw unsigned R0/R1 input/output: `((value * 90000) mod 2^64) / 10000`. Preserve multiply wrap before division; simplifying to `value * 9` changes large-input results. | `ev_a46f38e47229e3d7a4d31c6daa041e53e09d77607506434c636f9b169faa1eb1` |
| Unnamed `94e1305d`, `efe299c9`, `a870587f` | Their tail targets return constant `-1`, consuming no input registers. Preserve the provider's failure; this does not advertise a supported feature. | `ev_242f396b0ae979dfa3e4626f9d3d760c60a1c99047a12d1119347fcb602ece45`, `ev_fbc324d108bfe8855641f8365ce7bcdd94b0bba30592c35894bd33a6633690a3`, `ev_e43c761105bc659360a0cd581a5c93b6e7887409f765482031da3675828278ab` |

The division helper dossier is
`ev_89e2c75846b84b027d11b466eba0cda35e62761f99931ed13906eca6839b62cb`.
Decompiler-inferred void/32-bit signatures are not proof of the machine return
ABI. Separate bounded Unicorn 2.1.4 Cortex-A9/Thumb emulation checked both
register words for 81 inputs per time export, including high words and multiply
overflow. The image, stack and return sentinel were the only mapped memory;
interrupts were forbidden and no system, device or filesystem bindings existed.
VFP was enabled after the first diagnostic attempt exposed its use by the
integer-division helper. All 162 results matched the formulas above. The host
test vectors retain only numerical inputs/results, not provider code.

These names do not imply inverse operations: e.g. PTSToTime(90000)=1 while
TimeToPTS(10000)=90000 in this inspected provider. Higher-level time meaning and
other firmware revisions require their own evidence. The checked ISO timeline
API remains separate from these raw compatibility exports. Likewise, internal
owned packet/config leases are not evidence that Sony ReleaseBuffer frees or
extends guest unit-data lifetime.

Stream-info, read/ref variants, Reset and other helper dossiers are available
privately for the remaining lifecycle/structure work. Stream-info/reference/seek state
and ownership still need integration with the shared core; the existing
Open/Close tests establish current HLE behavior, not complete Sony conformance.
Normal MP4 availability and playback remain gated. This batch has no new
Switch execution or gameplay/performance claim.


## Deferred parsing and StartFileStreaming

Provider Open initialization calls the file-open callback and starts its reader
worker; parser/state construction occurs in the separate Start path. Evidence:
`ev_6ff75455317a367cb0927b36da8255dbf3e2e4eb1f6205191d348cf1ae336366`
and `ev_7fafdf8cb01ddf9bcea691079b803bde5ca13931c7138f902ecde1e70b1e39c8`.
This establishes deferred metadata preparation, not an absence of asynchronous
provider reads. The HLE uses positional reads on demand and creates no reader
worker. It now has an explicit connect/prepare split: track operations cannot
observe partial metadata, preparation errors leave the owned input closable,
and the existing eager internal open API retains transactional cleanup.

`StartFileStreaming` (`30e49e4d`) now prepares the shared container/sample tables,
returns the indexed track count and publishes movie duration in 1/10000-second
ticks. Failed preparation leaves count untouched and writes the uint64 `-1`
duration sentinel. Invalid handles or unmapped/unwritable outputs fail before
any output write. An OPERATING registry state pins the owner during callbacks;
concurrent/reentrant Start and Close reject that in-progress operation without
retiring the file. No registry mutex is held across file callbacks.

The constructor duration calculation is evidenced by
`ev_e7a713fc087431a3ee182f758d73c8b792e32821d831cf503736d4ba8c94b967`.
A separate bounded Unicorn run executed the actual constructor/division code
with seven owned v0/v1 mvhd payloads, including fractional durations and a high
word. Object methods, allocator and single-thread mutex services were modeled;
no filesystem, devices, kernel services or reader worker ran. This verifies the
constructor's duration arithmetic for those cases, not a complete Open/Start
execution. Four v0 numerical observations are independently exercised through
the HLE dispatcher with original container fixtures: 20/1000 -> 200,
1000/1000 -> 10000, 3003/30000 -> 1001 and 1024/44100 -> 232 ticks.

The HLE caches successful preparation. Repeated Start neither rereads the file
nor rewinds consumed samples; failed preparation can be retried before Close.
These retry/repeat policies are deliberate HLE behavior, not established Sony
conformance. Duration uses checked rescaling and rejects unknown/overflowing
values; malformed zero time scales are rejected by the container parser. The
provider's signed/wrapped arithmetic on extreme or malformed headers is not
reproduced by this checked path. Track counts currently reflect indexed tracks;
codec-specific provider filtering still needs validation with stream-info/unit
integration. Private pool/priority options and asynchronous read scheduling also
remain unimplemented. Normal MP4 loading stays gated.

Provider Reset evidence
`ev_dbe6fcb4ff1f7940e21cdff271660e7dda4738d77728a7ec7e87ded2aca741fa`
clears each enabled stream's sample index. Packet selection in
`ev_2bc531ff142aa386c742d8c810c842f7420b073744efbcd52c39d41fa62b47dd`
uses that index for end-of-stream and sample lookup, so this restarts enabled
streams through positional reads without an explicit parser seek. Disabled
indices remain unchanged. Enable consumes the low byte of its boolean argument and performs additional
stream state work on a disabled-to-enabled transition. Both exports are now implemented with enabled-track selection and real sample
state, as described below; neither returns an unconditional success.

Focused tests cover unprepared operations, failed preparation/retry, callback
reentry, close before preparation, retained packets after close, repeated
preparation without cursor loss, and a barrier-controlled Start/Close race.
The owned normal guest now writes a distinct 28-record v2 report and validates
Start count/duration for ordinary and sparse sources, plus deferred fragmented
rejection and cleanup. The unchanged three-record leak probe still validates
an unprepared live owner. Host source-model and ARM/Linux checks are separate
from Switch execution. No new native gameplay or performance result is implied.


## Shared enabled streams and unit delivery

Four additional NIDs now use the shared callback-backed session:
EnableStream `609e57ad`, Reset `40351e1a`, GetNextUnit `20a01112` and
GetNextUnitData `d092a066`. They acquire the same OPERATING reservation as
Start, so a callback cannot recursively consume or close its active owner.
Enable uses the low byte of its third argument, validates the indexed stream
and loads its actual codec configuration. Initial streams are disabled;
GetNextUnit returns 1 if no enabled stream has a sample, including EOF, 0 for
a unit and -1 for failure. Reset restarts enabled cursors and pending reads,
preserving disabled positions. Reset with no enabled streams is a no-op.

The observed little-endian guest unit record occupies 52 bytes:

| Offset | Meaning |
| --- | --- |
| `00`, `04`, `08` | 32-bit data address, writable capacity, payload length |
| `0c` | Preserved caller bytes |
| `10`, `18`, `20` | 64-bit PTS, DTS and duration in the provider's 90 kHz packet convention |
| `28` | 32-bit sync-sample boolean |
| `2c` | 32-bit indexed stream |
| `30` | One-byte video flag (AVC=1, MPEG4 audio=0 in the supported path) |
| `31..33` | Preserved caller bytes |

Evidence includes unit-fill helper
`ev_b9ada19e82c3738c2d944e54744083f16095fe348248f964b979762d76090df5`,
selection helper
`ev_2bc531ff142aa386c742d8c810c842f7420b073744efbcd52c39d41fa62b47dd`,
and direct inspection of the Data copy call's three argument registers.
GetNextUnitData takes a handle and destination: it copies the data/length from
the last successful caller record. That record must remain mapped. It does
not consume another sample. After Release clears its prefix, Data fails.
All record/data/destination spans are checked before writes; invalid output
records, partial mappings and read-only destinations fail without partial
record/copy writes. Inputs must remain stable during the operation.

Selection uses the earliest source offset among enabled next samples, as in
the provider's ordinary on-demand path. AAC/MPEG4 audio payloads are raw sample
bytes. AVC samples are converted from length prefixes to Annex B; the first
unit and reset-to-first unit receive parameter sets from the real avcC record.
The first injected NAL has a three-byte start code, subsequent NALs have four.
Later ordinary keyframes do not automatically repeat the parameter prefix.
The no-allocation parameter serializer checks all array lengths, output size
and overlap before writing; SPS-extension payload injection is explicitly
unsupported. Codec changes refresh the retained configuration; identical
AVC configuration bytes/dimensions do not force a new prefix.

Packet timing is a separate compatibility operation from the exact ISO
rescaling API. The inspected provider converts the media integer through
double/single precision, multiplies by the single-precision `90000 / scale`,
and truncates. DTS and composition offset are converted separately and added
for PTS. Duration uses the same float scale. This matters: a 166666666-tick
sample at scale 1000000000 yields 15000 packet ticks, whereas exact floor is
14999. A composition offset of -1 at scale 12288 yields -7, not floor -8.
The HLE preserves these normal-domain results, requires a positive signed-32-bit
private time scale, and rejects conversions outside signed 64-bit range rather
than invoking undefined integer casts. The
internal checked ISO timeline functions and raw PTSToTime/TimeToPTS exports
retain their separate contracts. Timing Evidence: `ev_7fcac3c4ad2b4d8c690594198f65a930b752bd0fc1bae0faeeb94e7409da14a3`,
`ev_8e78b2577c6fa62a2b5edddda2b98334862d64e4b9d1ef71b6520ab69d27b587`,
`ev_fd14d0ffcb5f4c12813c17049f596db00bb304df7e6b3189405a92e97f14a23f`.
Bounded actual-provider execution independently checks these observations.

Sufficient caller buffers are reused. If storage is needed, the HLE allocates
through the retained file allocator, adds 64 zeroed padding bytes, and owns
that buffer until Close. The default allocator honors requested alignment,
including 16-byte unit buffers on 32-bit builds. ARM tests exercise both default
and custom allocation paths with identical packet output. The combined size of those allocations is limited
to 16 MiB per file; there is no 64-frame allocation limit. Caller-provided
storage is never freed. Release only clears the record prefix and does not
free either kind of buffer. Close frees every HLE-owned unit buffer, pending
raw packet and retained codec configuration on the guest thread. Guest unit
storage therefore expires at Close, unlike independently owned internal
Mp4Packet leases. Supplied buffers that are too small can be replaced; the
caller remains responsible for its original storage.

A failed output allocation/range check retains the raw pending packet, so a
retry returns that sample rather than silently skipping it. Disabled pending
streams stay paused. Successful previews cache both the table result and next
cursor. The selected read consumes that cache only after successful payload
I/O; reset/seek invalidate it. A focused callback-count check proves that a
second peek and payload retry reread no metadata. This reduces repeated table
work during interleaving; it is not a measured Switch FPS improvement.

The private reference harness now executes the actual Start wrapper, box and
sample-table parsers, stream configuration, Enable, unit converter, Data copy,
Release and Reset against nine original/generated fixtures. Synthetic demux
size/read virtual methods supply owned bytes; bounded allocation and
single-thread mutex services are modeled. Every other import/interrupt is
rejected. The provider's Open worker and actual kernel/device services do not
run. On the initial read pass, all 709 units match the HLE on both host and
ARM/Linux: full payload, interleaving order, length, PTS/DTS/duration, sync and
video/index fields. Cases include mono 44.1 kHz, stereo 48 kHz, AVC+AAC,
repeated keyframes, faststart, signed ctts, a -1 composition offset and v1/high
media time scales. These are container/transport checks, not codec playback.

Reset-to-first payloads also match in the modeled provider run. One observed
post-EOF difference remains: the modeled provider reports zero duration for
the first reset AAC unit in three fixtures; the HLE uses the sample-table
duration and resets its cached table state. This has not been attributed to
real-worker or hardware behavior and is not claimed as full Reset conformance.
Extreme/malformed timing, stream filtering, edit semantics, reader scheduling,
metadata variants, reference reads, JumpPTS and private options still require
further verification. Both stream-info exports below are implemented;
normal MP4 module availability stays gated. No new Switch run or gameplay
performance claim follows from these host/ARM comparisons.


## Shared stream metadata exports

`d5b26179(handle, index, info)` uses a 320-byte compact record;
`8be0e3d3` / GetStreamInfo uses a distinct 344-byte record. Both require
prepared metadata and a complete readable/writable output mapping. Failures
leave output untouched; queries neither enable nor consume a stream. Callback
reentry cannot close the active file. Unpopulated caller bytes are preserved.

Offsets here are hexadecimal. Common type/codec words are at `00/04`
(video 0/AVC 1, audio 1/MPEG4 audio 2). Video words at `08..20` are sample-entry
width/height, SPS profile, reported level, reference count, reported buffering
and a 1 MiB read hint. `24` is preserved. The 64-bit interval at `28` is
floor(movie duration in 10000 ticks / sample count); `30` is the private
aspect value scaled by 1000000. Audio rate, sample bits, maximum/average
bitrate, decoder buffer size and channel count occupy `08..1c` in compact
records, `38..4c` in named records. Compact language text is at `38..3b`,
16-bit config length at `3c`, raw config bytes at `3e`. Named language is at
`50..53`, one-byte length at `54`, config bytes at `55`. Config lengths of
256 or greater leave length/data untouched. Language expands the three raw
mdhd five-bit values plus 0x60, then NUL; zero produces three backticks.
Both mdhd versions are supported.

Audio uses nonzero container rate/channels/sample bits first. If any is
missing, sample bits become 16 and the first two DSI bytes supply the raw
frequency index and channel field. This is not full ASC decoding: explicit
frequency and extension object types are not reinterpreted. Missing DSI uses
48000 Hz/stereo and leaves bitrate/config fields untouched. Truncated DSI
fails safely rather than reading outside the descriptor.

The bounded shared SPS reader independently parses EBSP escapes, scaling
lists, cropping, VUI aspect/timing, HRD and restrictions. Standard geometry,
level and aspect match ffprobe on nine owned clips. Provider metadata applies
separate legacy conventions: inferred DPB cap 15, reported level adjustment,
integer-truncated table aspect ratios, and a raw-EBSP timing skip dependent
on aspect id. These stay at the guest ABI boundary and do not change standard
SPS fields or decoder support. Legacy reads stay bounded to the SPS. Absent
VUI preserves compact aspect bytes; named aspect is defined zero because the
provider copies an uninitialized local. No stack contents are reproduced.

Bounded execution of the actual provider against 87 owned metadata cases
matches complete records on host and ARM, apart from that documented undefined
named aspect field. Cases cover container/DSI priority and fallback, frequency
and channel variations, level changes, NAL length variants, absent VUI and two
genuine SAR clips. Config mutations test metadata, not playable media. The
execution model retains the demux/allocator/mutex limits described above.
Relevant REA evidence includes
`ev_23cdf8d15a0e919b4b4948e9e22cde9e538188cef7ef6231356185fcafd72301`,
`ev_41d1b52c7e434081cb0c0c3c1a953e3d1c578e820b496975301937f2887e3a41`
and `ev_aea09c8c97ef477c569b0fcb61ff47d19137d4adeb7c0f7d03786cdc57783ba0`.
All 21 observed exports have implementations, including three verified constant
failures. Export coverage does not establish full provider conformance.
Additional stream rejection rules, multiple descriptions, malformed/extreme metadata, real
worker scheduling and playback need further validation. The normal gate stays
closed. These checks establish neither Switch playback nor frame rate.


## Indexed navigation foundation and remaining reference policy

Internal indexed preview now addresses a zero-based sample without consuming
it. A following read returns that same sample. Four sync lookup directions
distinguish strict before/after from inclusive before/after; missing stss means
all samples are sync, whereas an explicitly empty table has no sync sample.
Sync lookup binary-searches table entries. Indexed preview uses timing/mapping
runs and bounded size batches, not a walk through prior samples. Host and ARM
checks reach sample 4194303 with nine metadata reads and no payload reads. This
is metadata-work evidence, not Switch frame-rate measurement.

The session can atomically reposition any selected subset of up to 32 tracks.
It copies requested indices before callbacks and checks each selected sample
and media extent before committing cursors or invalidating preview caches.
Index equal to sample count represents EOF; larger indices fail. Unselected
cursors/caches and held packet/config owners remain valid. Callback reentry
returns BUSY. Failure injection at every metadata read checks that an error
in a later track cannot leave an earlier track moved. Real structural two-track
and 32-track fixtures cover the highest mask bit and a full-width EOF mask.

These internal primitives define neither private reference-read policy nor
the JumpPTS ABI. Reference exports are implemented separately below. New bounded actual-provider reference probes include missing
stss, repeated keyframes, mono audio, AVC/AAC and two video tracks; none execute
the original Open worker or kernel/device services. Observed private policy
selects the last enabled video and also repositions disabled companion tracks.
Ref2 selects a strictly later listed keyframe or returns END. Ref3 uses the
previous adjacent keyframe but falls back to the first outside those pairs,
including after EOF. Successful reference output leaves the selected cursor
on the returned frame, unlike ordinary consuming reads. The modeled provider
can assign a companion index beyond its sample count after EOF through cached
timing state. This remains a documented behavior to resolve at the guest ABI
boundary; internal APIs never expose an out-of-range cursor. No private policy
is silently replaced with the existing preceding-DTS seek operation.


## Shared reference-read exports

GetNextUnit2Ref (`32a15788`) selects a strictly later listed keyframe;
GetNextUnit3Ref (`40c64dc0`) selects the previous adjacent listed keyframe,
falling back to the first outside those adjacent pairs, including after EOF.
Both choose the last enabled AVC stream. No enabled video returns -1; no
qualifying reference returns 1 without changing the caller record. An absent
sync table returns 1 for these private operations, independently of the ISO
sample iterator's all-sync interpretation. Success returns a real converted
unit, updates GetNextUnitData, and leaves the selected logical cursor on that
same sample. Companion tracks reposition by the selected private PTS, including
disabled tracks. A retained ordinary-read retry packet counts as its logical
unconsumed position and is replaced only after successful repositioning.

Indexed packet leases share the normal checked byte/object budget and lifetime
rules, but never consume a cursor or invalidate a cached preview. The unit
serializer stages conversions, ranges and newly allocated buffers before the
atomic multi-track reposition. It publishes payload and caller record only
after positioning succeeds. Failed output preparation or metadata/payload I/O
leaves cursors, pending packets, last unit and caller record intact; staged
buffer storage is freed. Packet/config inputs remain immutable during the
deterministic serializer stores, and file callbacks cannot close an active call.

AVC parameter prefixes are repeated for every delivery of sample zero, including
a non-consuming reference followed by an ordinary read of zero. The first-ever
nonzero reference receives the initial prefix; subsequent nonzero reads use the
ordinary bootstrap state. This behavior belongs to the shared serializer.

Companion alignment uses the provider's float conversion from private PTS back
to source ticks, then a checked decode-interval index. Exact end maps to EOF;
out-of-duration targets preserve the companion position. The modeled provider
can instead produce an index beyond sample count after EOF through cached
timing state. The HLE deliberately retains valid cursors and recomputes table
indices. Variable timing/composition-run behavior and real reader-worker
scheduling require further validation; these calls do not enable normal MP4
availability or establish playback. JumpPTS and reader controls are described below.

Relevant provider REA evidence:
`ev_2ef8339cba905610dc4b10cbdeaf7bc9f5ddd901b8f25890dee39220a1ea1991`,
`ev_76071dfdcf5db1e2c9f74852c15ed5476a91173e609991115bc3de43a6429fca`,
`ev_4e469767deca0b4e5f36789a0dae161e4620f09d31db97615f3df9ce3b50786d`.

Validation covers 224 sequences / 1344 steps across 14 owned fixtures on host
and ARM. 215 sequences match the original bounded provider model exactly
(allocation pointer/capacity excluded). Nine differ after backward/EOF timing
history, including companion indices beyond sample count and a zero duration;
following packet order can consequently differ. Raw discrepancies are retained,
not classified as full provider conformance. Fresh execution of the actual
timing helper agrees with all seven divergent alignment targets, and a fresh
v1 reference reports the correct 15000-tick duration. Independently expanded
ISO timing/sync tables, ffprobe packet extents, source payload bytes and a
Python float32 projection validate all 1344 HLE steps under the checked
stateless positioning policy. This separates modeled cache history from source
data; it does not prove original-worker or hardware equivalence.


## Global JumpPTS export

JumpPTS (`96676ba0`) accepts a handle and unsigned 64-bit private timestamp;
ARM32 places the timestamp in R2/R3 and leaves R1 as the alignment hole. The
ARM test calls through a four-register trampoline with a nonzero R1 sentinel
and a separate high-word rejection case. No prepared metadata returns -1;
no enabled usable stream returns -3; no qualifying position returns -2.

Selection prefers the last enabled video. Without video, it selects the first
enabled stream whose logical cursor is before EOF; audio-only EOF returns -3.
For ordinary multi-run timing, requests before the second sample's private DTS
select sample zero. Otherwise the first adjacent private PTS interval containing
the request supplies a decode-order index. With multiple listed sync samples,
that index is mapped to the nearest listed index, ties forward. A single sync
entry does not impose that mapping. Missing video stss rejects the seek.
The earlier forward-only observation of a next keyframe was insufficient to
infer a ceiling rule; adjacent-index and backward probes resolve the selection.

One-run audio has a separate observed rule: it returns the following index,
including index one at timestamp zero, and excludes the final interval. The
fallback last-sample bound mixes raw tkhd duration and twice the media scale,
with signed 32-bit doubling and unsigned two-word wrap. These private conventions
stay separate from exact ISO DTS seeking and checked time rescaling.

A successful seek to sample zero resets every track, including disabled ones.
Other successful seeks reposition companion tracks only when their private PTS
differs from the selected PTS, using the checked alignment policy described for
references. Selecting a video already at EOF resets enabled stream positions
even if the requested position is subsequently rejected with -2. That side
effect is implemented, rather than replaced with a new failure-preservation
rule. On-demand metadata I/O failures return -1 and preserve the old cursors,
cached previews, pending packets, last unit and converter state. Position plans
commit atomically after validation. Successful seeks refresh the selected AVC
converter prefix; held output buffers and GetNextUnitData remain valid.

Selection walks only timing/composition metadata, without payload, chunk or
size-table reads per sample. Its local timing cursor reads each run once;
the 4194304-sample structural host/ARM walk needs four timing-table reads.
Final selected media extents are checked before commit. This is metadata-work
evidence, not a Switch FPS measurement. A one-sample video uses bounded first/
last handling rather than reading a nonexistent second timestamp.

REA evidence includes `ev_8d9bf6c2345949d6fd761669216b207f9e5a56bf47895470d29cfe7896d8ac72`
and `ev_3e401c9225fcb3979ef82ca04ec5b63fface14f94569457dc9badbb2a618eb87`.
Owned constructor mutations distinguish tkhd duration from mvhd duration/scale
and mdhd duration in the private fallback bound. Bounded helper execution
checks both direction arguments and the one-run audio path. The original
Open worker, kernel services, reader scheduling and Switch execution remain
outside that model; normal MP4 availability stays gated.

Jump validation covers 180 sequences / 1440 steps over nine owned fixtures,
including B-frames, a one-frame file and v1/high-scale timing. All return codes
and payload hashes match the bounded original-provider model; 170 sequences
match all checked fields (allocation pointer/capacity excluded). Ten retain
timing-history differences: 16 timestamp/duration observations and two disabled
companion-position observations. Fresh original-code states reproduce the HLE
values at five representative outputs and the divergent companion index.
Those diagnostics match on host and ARM. Independent expanded ISO tables,
ffprobe extents, source payload bytes and private float32 rules validate all
1440 checked HLE steps. Raw differences remain recorded as partial provider
conformance; they do not establish real-worker or Switch equivalence.


## Reader controls and bounded read-ahead

The remaining control exports operate on file input, not playback position:
`CB91CEBC` is void and enables read-ahead, `D2871F1C` is void and drains/bypasses
read-ahead, and `C05DFF01` returns zero after requesting reader stop. The first
two require prepared streams; stop also applies before Start. Resuming clears
bypass without restarting a stopped reader. Stop retains already-ready bytes;
large reads (at least 65536 bytes) and HTTP(S) callback paths bypass the reader.
The original wrapper returns zero for a null handle. HLE stale handles are
rejected without dereferencing guest memory; void stale-handle calls do nothing.

REA evidence: `ev_e233cba1b09871fffee841f9dbfc1de69af9486123b1f7bde84ff3f4665ccce1`,
`ev_1053ebdc102d2f7a14df1482f3a1700a0eb714e24da2c67348b102d848553172`, and
`ev_9144b0af5153da43558325a2c43b421aa82f6bf6916ca282369705239c4dc85c`.
Bounded execution checks actual wrappers/helpers using owned empty-queue reader
state and a mutex model. It checks prepared guards, repeated pause, resume,
stop, no restart and missing worker/demux paths. It does not run the original
worker or prove queued-block disposal or kernel scheduling equivalence.

The shared HLE input supplies a lazy, per-file 64-KiB cache for smaller reads.
Existing uncontrolled internal inputs retain direct I/O. Guest MP4 inputs use
this controlled adapter; all callbacks remain on their calling owner thread.
Controls use an opaque atomic object and pin file lifetime across active I/O,
without retaining the registry mutex across callbacks. Pause invalidates the
logical cache and reads directly; stop prevents future fills, including when
requested reentrantly or from another thread during a callback. Stop is
cooperative: a blocked callback must return before its active fill can abort.
No media cursor, pending packet, codec state or unit buffer is cleared by a
control alone. Allocation/read failures do not publish a partial cache window.
The cache costs at most 64 KiB per open guest file (16-file limit).

Host ASan/UBSan and ARM32 QEMU UBSan tests cover window crossings above 4 GiB,
partial final windows, short and invalid reads, retry, pause/bypass/resume,
stop retaining ready bytes, direct-read exemptions, callback reentrancy and
cross-thread stop while I/O is blocked. A synthetic workload of 1000 eight-byte
reads in one window uses one source callback. This measures callback reduction,
not elapsed performance or Switch FPS. Read-failure transaction tests explicitly
use the public bypass control so the injected failures remain reachable.

All 21 export entries still leave general compatibility work: Open workspace
allocation/flags, stream filtering, timing-history discrepancies, scheduling and
decoder/playback integration remain incomplete. The normal media gate stays
closed. No Switch install, playback or performance result is implied here.


## Enabled-track selection and Open work words

The original track constructor tests tkhd flag bit zero before reading media
metadata. Disabled tracks are omitted; the stream list is compacted in source
trak order. Flag bit one is not an enabled test. A 32-combination owned AVC/AAC
matrix covers flags 0, 1, 2, 3, 4, 5, 7 and 0xffffff. No retained tracks makes
Start fail, preserves its count output and publishes duration -1. Movie duration
still comes from mvhd when at least one stream survives.

`mp4_movie_read_enabled` applies this selection before parsing disabled media,
checking retained IDs or opening sample tables. Its 32-track limit counts the
retained selection; every visited child still consumes the shared box budget.
An absent tkhd omits the track. Invalid retained tracks remain errors. The
ordinary container reader continues to return all tracks, including disabled
ones. `mp4_session_prepare_enabled` fixes the compacted indices for the session;
a prepared session rejects switching between enabled-only and all-track policy.
Start uses this path, so stream metadata, enable, unit records, references and
JumpPTS all address the same compacted indices. Empty selection stays closable.
This does not reproduce the original worker-destruction side effects on failed
Start or establish every malformed/unsupported-codec track rejection rule.

REA constructor evidence: `ev_d6cc7704f469a5ff6f5eb77916651bd56bf0ee8d06a7b5bd0e3de4f428dbdd85`.
Actual original parsing/unit execution over four owned enabled-only/reordered
clips validates 48 packets against host and ARM custom/default allocator HLE
outputs, including compacted stream numbers, timestamps and full payloads.
The model uses positional demux/allocator/mutex substitutes, without original
Open, worker scheduling, kernel services or Switch playback. Host/ARM sanitizer
tests also cover v0/v1 headers, invalid disabled media, missing tkhd, every
selected-path I/O failure, output preservation, 33 source tracks with 32 retained,
highest retained track remapping and packet leases after close. Structural test
fixtures now explicitly mark intended tracks enabled. Their generator preserves
its one-track exported source instead of overwriting it while adding 2/32-track
header arrays; the owned Open probe is regenerated from that source.

Original Open-wrapper evidence `ev_a34bcff187b72f6ffd10fdf2b727eaab8f882109c8915ecbf0b6018080929b1a`
resolves two work words: configuration3 (R3) is the mspace backing pointer and
configuration4 (first stack word) its byte count. The original rejects a null
backing pointer. Configuration5 reaches file-worker thread creation as base
priority plus 15; configuration6 is retained globally and propagated into demux,
reader and stream state, with its complete meaning still unresolved. These
observations correct the earlier unspecified work-word ledger. The HLE still
retains these words and uses its existing bounded allocation/reader policy;
provider workspace allocation and scheduling conformance remain unfinished.
Normal media availability stays gated; no hardware FPS or playback claim.


## Owned MP4-to-AVC native integration

A dedicated guest now passes actual MP4 unit records through GetNextUnitData
into the public AVC decoder API. Original six-frame 32x32 B-frame media has
independent FFmpeg-decoded YUV planes and independently projected 90-kHz PTS
references. Each output pixel, timestamp, pitch padding, record guard and
allocation guard is checked, including delayed frames from DecodeStop.
Three cycles exercise cached reset, paused/direct reset and resumed JumpPTS,
then backward-reference preservation followed by ordinary decode. Forward
reference correctly returns EOF for this single-keyframe clip; reference reads
are not assumed to consume an ordinary unit. After close, ReleaseBuffer clears
the retained record and allocator/file counters balance.

On Switch, installed runtime 30ead674f0edf7d421a9d717f0faa1df8f4520ea and guest
SHA256 7a606eefb982638baba0fe44468688149f30d27c807b0be1cce4e5be3e2c1119 produced
121 fresh PASS records / 18 verified frames, byte-identical to the sanitized
host source model. Network logs identify the runtime and guest and report guest
exit zero, process zero and load_process_close zero. HOME/A Start was observed;
injected input was detached. The guest, TLS/module/launch configuration and
prior diagnostic flags/reports were restored by exact readback. The upgraded
installed runtime and matching root SDK remain; shader cache was untouched.

This validates the owned headless parser/unit/decoder path on hardware. It does
not establish displayed video, audio, game playback, worker scheduling, Open
workspace conformance or gameplay FPS. The normal MP4 module gate remains
closed pending remaining compatibility/integration work.


## Bounded preparation/unit/decoder diagnostics

The existing opt-in media probe now records MP4 source connection, Start results
and internal preparation status, metadata/enable results, initial unit sizes,
stream indices and timestamps, seek/reset/data-copy/close results. Each file
records at most four initial calls per operation plus its first error and EOF.
The flag is captured when the file opens; controls do not touch trace counters.
Unit op numbers are 5 ordinary, 6 forward reference, 7 backward reference.
Records occur while the owner operation still pins the file.

AVC diagnostics cover validation exits as well as backend results. Operation
numbers are 0 init, 1 term, 2 query memory, 3 create, 4 delete, 5 decode, 6 flush,
7 drain. Each operation records four initial calls and its first failure using
atomic counters. The first four emitted frames also report dimensions, format
and PTS. The existing media recorder still requires its opt-in flag and enforces
the global 256-record bound. Diagnostic tracing does not change API returns,
output mutation, ownership or normal module availability.

A fresh original-game run on 30ead67 completed all 45 startup callbacks and
opened two MP4 handles, then displayed black while submitting one-draw scenes.
The earlier 21-draw autosave scene had visibly corrupted textures/text. Its
median measured scene CPU time was about 14.27 ms, with 13.50 ms in texture
handling; black one-draw scenes took about 1.10 ms. The longer observation
window submitted about 29.92 buffers/sec. These are scene/submission metrics
from best-effort UDP, not displayed or gameplay FPS. The old records prove
Open success only, so preparation and decode need the added trace before
attributing the black screen to a particular stage. Shader binary cache hits
were observed without misses, while GLSL translation still ran during startup.


Raw file-callback diagnostics now forward the original open/close/read/size
functions and object unchanged through a retained owner proxy. The bounded
records include source size, read offset, requested count, raw returned count,
destination and callback/object addresses. No payload bytes are recorded and
no callback result is reinterpreted or retried by the proxy. This distinguishes
callback I/O errors from later container validation failures while preserving
64-bit callback arguments/results, copied tables and exactly-once close.
The d6ce52b game trace narrowed the failure to preparation: handle one reports
MP4_SESSION_IO_ERROR, handle two MP4_SESSION_INVALID, with no AVC API records.
The 8ab922a trace confirmed positive initial reads, then a raw -1 at offset
740098048 for the first handle. No zero read was observed. Both callbacks
reported a 1596161360-byte source. Open success alone does not establish a
playable source; the failure is still before any traced AVC API call.


Provider discovery and containing files
---------------------------------------
Actual provider Start over owned ordinary and faststart clips accepted a
three-byte suffix, an invalid box suffix, another moov, and a moof after the
complete movie. Each case made the same 67 modeled demux reads as its baseline,
without reading the suffix. Changing the mdat tag to free also preserved Start,
Enable, and the first packet's 1836 bytes. These are bounded CPU observations of
the original parser/state over owned bytes with modeled demux, allocator, and
single-thread mutex services, not Open-worker or kernel execution.

Guest discovery therefore stops after the first complete moov, retaining
enabled-track selection. Its sample tables are validated without rescanning
the containing file for media boxes; checked sample extents remain within the
advertised reader size and failed payload reads remain errors. Generic internal
mp4_movie_read/mp4_samples_open keep full top-level validation and mdat bounds.
Malformed metadata/tables, arithmetic overflow and out-of-reader packets are
still rejected. Public-call tests cover cached trailing garbage and a direct
callback advertising over 4 GiB while refusing post-metadata reads. This
corrects a shared provider mismatch; a hardware rerun is required to establish
whether it resolves the observed game's preparation failure.


## Per-stream metadata diagnostics

Opt-in MP4 diagnostics retain the first successful metadata query for each
track in each of the compact and named APIs, up to 32 tracks per API. Repeated
queries use the existing four-call allowance and first-error/EOF rules; the
global 256-record report limit still applies. Records include the caller,
type/codec, raw words at byte offsets 8 through 32, interval/aspect words,
language and configuration length. Unpopulated fields retain caller bytes, so
raw words are diagnostic observations, not necessarily meaningful metadata.
No codec payload bytes are logged. Normal return values, output preservation,
stream enablement and decoder behavior are unchanged.

An owned 32-track audio fixture checks both APIs through index 31, repeated
queries, invalid-index output preservation, diagnostics disabled and subsequent
stream enablement on host and ARM. This does not establish game playback.


## Metadata caller stack candidates

Opt-in diagnostics add one MP4_INFO_STACK_CANDIDATES record per file after
the first successful metadata query. On an uninstrumented ARM32 build it scans
at most 1024 readable bytes from the current native caller frame and reports
at most 16 unique words with executable mappings and valid ARM/Thumb alignment.
It queries candidate mappings without reading their code. A shorter readable
prefix is used near a stack boundary. Host64 and address-sanitized builds emit
no native frame candidates; synthetic scanner tests remain available.

This is a bounded heuristic, not a stack unwind: saved function pointers or
data can resemble return addresses. Candidate offsets and addresses only guide
subsequent source-bound inspection; they do not establish a complete call chain.
The current frame must stay mapped during the scan; foreign threads are never
inspected. Logging is disabled in normal mode and retains the global report
budget. Guest return values, stream records and lifecycle remain unchanged.

The owned MP4 decode probe builder accepts --stream-info to create a distinct
version-2 guest and mp4-decode-probe-v2.txt report. It adds compact/named
metadata geometry and canary checks before the existing decode pipeline: 123
checks across 18 decoded frames. Pass --metadata to its report verifier.
The default version-1 guest and 121-check report contract remain unchanged.


### Focused synchronization diagnostics

With media-probe.enabled present, the first successful metadata query per file
focuses its current native thread until media teardown. Repeated queries do not
reset the per-thread budget of 32 contended acquisitions or registered-object
errors. Each acquisition can emit WAIT and WAKE records under the existing
256-record report limit. Expected try-lock contention remains quiet. Named
mutex records contain the internal lightweight result before public error
translation. Unregistered/invalid work-area errors are not included.

Waiters are enqueued and reference-counted before the registry lock is released
for logging. Copied identifiers, ownership, counts and caller addresses are
reported without dereferencing guest code. Logging runs outside the registry
lock; deletion, replacement and handoff may proceed while it runs. A WAKE row
retains the original WAIT snapshot and supplies the eventual result. Diagnostic
file I/O changes timing and can consume a timeout. These records locate waits;
they do not by themselves establish a deadlock or a kernel implementation bug.
Lifecycle generations invalidate other threads without acquiring a logging
lock on the acquisition path. No title addresses or game-specific filters apply.
