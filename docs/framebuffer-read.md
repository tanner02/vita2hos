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
ordering mechanism would be incorrect. Multisample framebuffer reads currently
return `SCE_GXM_ERROR_UNSUPPORTED`; sample-aware variants remain required.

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
with host UAM. These checks do not execute the GPU. Native pixel validation,
overflow/retirement observation and original-game rendering/performance results
are pending; no game rendering fix is claimed yet.
