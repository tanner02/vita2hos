Fragment programs with `FRAGCOLOR_USED` require the previous attachment value
in their output register bank before running USSE. Supplying zero loses
programmable blending. The backend uses the pinned converter's texture-barrier
path to emit a coherent `imageLoad`, not its unsupported interlock path.

Single-sample color attachments permit image load/store and omit hardware
compression. Descriptor 32 holds the attachment; fragment storage-image binding
0 selects it independently of sampled texture bindings 0..31. Changing between
fetching and ordinary programs refreshes the descriptor table even if their
sampled-texture masks match. Program creation freezes the read requirement;
draw submission does not reread caller-owned GXP memory.

Without compiler interlock, the renderer completes preceding primitives and
invalidates the image cache before each ordered primitive can read the target.
Instances retain their outer ordering. Strips/fans expand into immutable U32
triangle lists, preserving winding and the default last provoking vertex.
Ordinary draws retain their existing submission path. This conservative
fallback can cost performance; batching overlapping primitives without another
ordering mechanism would be incorrect. Multisample reads and non-fill triangle
polygon modes return `SCE_GXM_ERROR_UNSUPPORTED`. The latter can generate
overlapping fragments inside one triangle, requiring additional ordering.
Sample-aware variants and non-fill mode support remain required.

Additional command storage is acquired through deko's overflow callback and
retained until queue retirement. The writer returns to the original guest VDM
ring before overflow blocks enter the bounded staging pool. The callback has
no failure return, so allocation failure terminates the native process instead
of continuing with insufficient command memory. Existing scene timing records
include command block/byte counts and ordered primitive counts.

The `VITA2HOS_FRAMEBUFFER_READ_PROBE` guest variant uses a guarded 4 KiB VDM
ring and an owned derivative of `clear_f`: native/previous-color flags enabled,
primary instruction count zero, secondary code and its initialized uniforms
retained. This exposes the initial output register value. NONE blending checks
passthrough; ADD ONE/ONE doubles each covered pixel, distinguishing two ordered
overlaps (fourfold initial color) from stale reads. Fifteen cases check 60 exact
samples across lists, separate calls, U16/U32 indices, strips/fans and both cull
modes, instances, untouched pixels and 256-draw pressure. This derivative tests
the host backend and does not establish Vita shader validity or equivalence.

Host ASan/UBSan and ARM UBSan checks cover primitive planning, bounded expansion
and attachment flags. The shader integration suite has an offline
`--framebuffer-read` option and checks image-read generation versus the previous
zero fallback. Eight captured fragment programs also translated and compiled
with host UAM; those checks do not execute the GPU.

Runtime `3bbcfd4` passed the unchanged packed-input guest (51 PASS tags, 24
samples) and the new backend guest (61 PASS tags, 60 exact samples). The latter
used a guarded 4 KiB VDM ring. Its 256-draw scene recorded one additional 64 KiB
command block and 256 ordered primitives; the ring guards passed afterward.
Native launch and load-close returned zero and HOME was observed. One separate
`Process finished` UDP row was absent, so it is not claimed as observed. The
first attempt was stopped prematurely during slow report progress; only the
complete retry supplies the 15-case result. No GPU hang was established.

The pressure scene spent 118,316 of 119,990 recorded microseconds in uniform
staging. This is a diagnostic workload, not an FPS measurement; staging
allocation remains a performance candidate. The first original-game run stayed
black before its first observed shader completion and was stopped remotely.
A subsequent diagnostic launch reached the autosave screen. Black mattes
changed to light boxed/incorrect transparency; the scene remains corrupted.
Delivered Cross and Start inputs were observed, with no gameplay established.

On-demand samples from the traced main and render UIDs mapped to native
condition-variable waits. All three bring-up-thread samples mapped to
`svcSendSyncRequest`, with caller frames in `fsFsGetEntryType`. This establishes
that the sampled thread was performing filesystem entry-type queries; it does
not prove one continuously blocked request or isolate background writes as its
cause. Progress later continued. The trace contained 237 cold frontend shader
records (median GLSL 45,533 us, UAM 963,646 us). Changed shader sources and cache
populations prevent a matched performance claim. In 6,455 observed autosave
scene records, median CPU submission time was 5,488 us, including texture-cache
checks of 4,513 us and uniform staging of 87 us. These are not GPU/FPS timings.

Subsequent source changes expose balanced, nestable native cache-activity scopes
and hold one around the complete translation wrapper, including GLSL/UAM and
every success/error return. Background writes previously could start after the
cache API quiet period while compilation was still running. Already active
atomic writes remain non-preemptible. Host ASan/UBSan and ARM UBSan passed all
seven cache scenarios each, including nested scopes and delayed quiet-period
drain; host TSan passed normal and quiet scenarios. SDK object compilation also
passed.

Runtime `6ad003c` subsequently passed the unchanged 51-tag packed-input guest
and draw v22 from `60a8688`: 18 cases, 72 exact pixel checks and 64 PASS tags.
The additional patterned passthrough checks different values at four framebuffer
coordinates. Both non-fill triangle modes returned `805b0009`, preserved sampled
pixels and left the guarded rings intact. Native exit/launch/load-close returned
zero and HOME was observed. Its derived frontend revision is
`7421d494357a9377ae7beff2650b6c56a9e62fdd304898b886d053d91e135d8f`;
backend `350b7f9d0e052c48ed076aeb4efc5e39fac3314a0ce41acc03d4624c5c0dd548`
is unchanged. The new report verifier rejected nine mutations of the actual
positive report.

The owned CPU check inherited FPSCR `60000000` (flush-to-zero disabled) and
preserved its complete environment. One affected game's stored font shader
matched ordinary host GLSL and compiled DKSH byte for byte. Forced-flush host
translation zeroed packed constants and produced different output, which did
not match that native cache entry. Flushing is therefore not supported as the
cause for this shader; this does not validate every shader's Vita semantics.
No complete game rendering fix or FPS gain is claimed.
