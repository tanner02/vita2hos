# UAM indirect-load clone regression

The standalone coordinate regression is run with:

```sh
python3 tests/uam/run-native-coordinates.py --build /path/to/uam-build
```

It reproduces the original unresolved desktop framebuffer-state constant used
by `dFdy`, `dFdyCoarse`, `dFdyFine`, and `interpolateAtOffset`, then verifies that
the patched TGSI preserves each operation without requiring that external state.
The runtime's UAM forces native upper-left coordinates and has no desktop state
updater. Its build-owned TGSI object omits that transform. The SDK is unchanged;
source hashes guard the patch and the backend cache revision includes it.
Generating the SDK expression enum header also requires Python Mako.

`--sanitize --ignore-upstream-leaks --ignore-upstream-vptr` explicitly checks
address bounds and undefined behavior excluding Mesa's existing `exec_list`
sentinel downcasts. It does not establish leak freedom or vptr correctness.
Native pixel execution is a separate check using the optional replay fixture
in `tests/native`; frontend tests alone do not establish GPU correctness.

`clone.cpp` is an original IR-only fixture. It constructs a global load with
two address dimensions and checks that a shallow instruction clone retains
both indices, their address values, and `usedAsPtr` on each source. It uses
explicit result checks even when UAM is built with `NDEBUG`.

Against a completed Linux Meson/Ninja UAM build:

```sh
python3 tests/uam/run.py --build /path/to/uam-build
```

The runner reuses the build's actual compiler and link commands, replacing
only the CLI main object. Temporary test files are removed afterward; it
does not modify the UAM source, build objects, or installed SDK. Compiler
launchers and configured sanitizer/LTO link flags are retained.

The reference source at commit `5a5afc2bae8b55409ab36ba45be63fcb73f68993`
fails with exit status 1. Apply the standalone patch to an isolated source
copy, rebuild it with Meson, and repeat the test; it must print PASS and
exit 0. The runtime applies the same fix to its SDK source and archive in
the CMake build directory. The separate host wrapper test checks that normal
optimization level 3 is requested.

A private shader captured from the prior Pipeline compiler fault reproduces
the crash at optimization levels 2 and 3. Disabling MemoryOpt alone or
preserving clone metadata allows it to compile. Three patched level-3 replay
runs also succeed. That game-derived input is intentionally not distributed.
This fixture tests cloning, not GPU execution or game startup.

## Live-range interval index

The runtime also rebuilds the SDK interval utility object with a synchronized
side index for overlap queries. It preserves the `Interval` class layout and
invalidates stored ranges on extend, clear, destruction and the consumed side
of unify. The preparer checks the complete normalized source/header hashes so
SDK changes require a review of every mutation path. The installed SDK is not
modified. The compiler wrapper still serializes UAM's other global state.

```sh
python3 tools/prepare-uam-intervals.py --source /path/to/uam/mesa-imported/codegen/nv50_ir_util.cpp --output /tmp/uam-index.cpp
python3 tests/uam/run.py --build /path/to/uam-build --fixture intervals --interval-source /tmp/uam-index.cpp --sanitize
```

The original interval fixture uses a separately coalesced range-vector oracle
for 700,000 seeded mutations, overlap and containment queries, copies, clearing,
unification and four concurrent workers. The indexed variant additionally checks
that every cache entry retires after interval destruction. The runner validates
the generated implementation and rejection of changed SDK source/header input.
Omit `--interval-source` to run the same semantic fixture against the original
implementation. Sanitizers instrument the fixture and included utility source;
the remaining existing UAM objects retain their original build flags.

Private shader replay timing and output-byte comparisons are separate from this
semantic test. Host speed improvements do not prove Switch compilation speed or
GPU correctness; those require native validation.

## Bounded DKSH output

The runtime emits DKSH directly into a checked RAM allocation. It generates a
build-owned SDK header with a layout-neutral friend declaration and rebuilds
the compiler interface with that same declaration. Installed SDK files remain
unchanged. The backend cache revision includes these sources and build options.

```sh
python3 tests/uam/run-memory.py --build /path/to/uam-build --sanitize
```

This compares the production writer byte for byte with the original file writer
across all six stages and a constant-data shader. It checks short buffers,
unaligned destinations, guards, address overflow and compiler-storage aliases.
Use repeated `--input /private/shader.glsl` options for additional fragment inputs.
The runner rebuilds the interface in a temporary directory; existing backend
objects retain their configured instrumentation. `--reference-only` runs the
original file path without invoking the new writer. If that baseline exposes
upstream leaks, `--ignore-upstream-leaks` explicitly runs address/undefined checks
with leak detection disabled; that result does not establish leak freedom.

On Switch, `/vita2hos/uam-output-probe.enabled` selects a startup-only six-pair
comparison before any guest runs. `/vita2hos/uam-output-probe-v1.txt` records
byte equality, buffer guards, cleanup and alternating file/RAM emission timings.
The flag is absent by default. File timings include creation, write, read and
deletion; RAM timings cover bounded emission and validation. These measurements
do not establish game FPS or total shader-compilation speed.

Validate a downloaded native report with
`python3 tests/uam/verify-output-probe.py /private/uam-output-probe-v1.txt`.
The report records the native comparison result; SD cleanup and title closure
must also be checked independently on the console.

Runtime `48e416f` passed six native byte comparisons with intact guards and
short-buffer rejection. All six reserved temporary paths were independently
confirmed absent afterward. Median RAM emission/validation was 1 microsecond;
median file creation/write/read/deletion was 42,097 microseconds (512/1024-byte
outputs, alternating order). This isolates the removed output roundtrip, not
cache persistence, full compilation, loading time or game FPS.

The same native runtime passed the existing framebuffer-read guest's 18 cases
(16 render cases and two expected unsupported-mode refusals), with 72 exact
pixel checks and clean native process/launch closure. The report SHA-256 was
`2e126b3e75c55976e7832ddf39475d4f2fe222a7be95b08c9099e369a343792f`.
Host byte comparisons passed 14 inputs: the seven owned cases plus seven private
captured fragment shaders. Host ASan/UBSan and emulated ARM UBSan wrapper tests
passed allocation/capacity/cache failure contracts. Real-backend leak detection
still reports 7,089 bytes in 70 allocations in the file-only baseline as well;
the explicitly leak-disabled bounds result does not resolve those upstream leaks.

## Native packed-half arithmetic fixture

`/vita2hos/shader-math-probe.enabled` selects a startup-only 8-by-1 offscreen
render with owned GLSL, before any Vita executable runs. Three passes check
SSBO-loaded packed-half carriers (including encodings that are subnormal as
float32), a decimal carrier literal, and half pack/unpack around exact fractional
arithmetic. The probe saves FPSCR, disables flush-to-zero/default-NaN and selects
nearest rounding only while compiling its shaders, then restores the complete
register. Normal launches do not change the floating-point environment.

The report is `/vita2hos/shader-math-probe-v1.txt`. Validate it with
`python3 tests/uam/verify-shader-math.py /private/shader-math-probe-v1.txt`.
Two preceding eight-pixel clear/draw controls check the render/readback setup
before the half operations. The independent Python oracle decodes IEEE half values rather than copying the
fixture's integer reference table. It requires 24 exact four-component float32
vectors written to a storage buffer, 24 green coverage pixels, 16 magenta control
pixels, and all buffer-guard checks. Controls use only zero/one color channels;
RGBA8 byte quantization is not used as an oracle for the arithmetic. This tests the native GLSL compiler/backend, not Vita
GXP equivalence or complete game rendering. Native execution is still required;
compiling the fixture alone does not establish a passing GPU result.

GPU work must finish its fence before any resources are freed. A failed or
timed-out fence returns the dedicated process-exit result with allocations still
mapped, so Horizon reclaims them together. Probe flags/reports must be backed up
and restored, and HOME must be observed before replacing active SD files.

The flag accepts `opt=0\n` through `opt=3\n`; a legacy `1` selects level 3.
Only the arithmetic fragment shader changes optimization level; both render
controls remain at level 3. On runtime `a7331ea`, levels 0 and 1 passed, while
levels 2 and 3 wrote the destination GPU address into the first two result
components. The same failure remained after the lifetime fix in `afe51f6`.
Runtime `f8ccb1d` passed all 96 exact components, 40 control/coverage pixels,
and three guard checks at both levels 2 and 3 after disabling only Maxwell
indirect global-store coalescing. Other level-3 optimizations remain enabled.
This is a conservative guard around the demonstrated unsafe transformation;
it does not establish the underlying code-generation defect or a game fix.

Instrumenting the original optimizer also exposed a separate stale-instruction
read in two constant-multiply folding branches. Their successful replacement
paths now return before the epilogue accesses the deleted instruction. The
eight-case real compiler test, including the arithmetic shader, passes with
the replacement optimizer and wrapper instrumented by ASan/UBSan. Other host
compiler objects are from the existing build. The known file-writer baseline
leaks still require the explicit `--ignore-upstream-leaks` option; they are not
fixed by these changes.

`tools/prepare-uam-optimizer.py` checks the complete normalized SDK source hash
before generating a build-local replacement. CMake replaces the original
optimizer archive member and includes the source and patch tool in the shader
cache revision. The installed SDK is unchanged. To run the host test against
that generated implementation, add `--optimizer-source /path/to/nv50_ir_peephole.cpp`
to `run-memory.py`, plus `--input /path/to/owned-math.frag` for the arithmetic
fixture. Host compilation alone does not validate GPU result semantics.

The same `f8ccb1d` native runtime also passed the existing owned Vita framebuffer
guest: 18 cases (16 render cases and two expected mode refusals), 72 exact pixel
checks, intact ring guards, and zero process/launch/close results followed by HOME.
Its report hash remains
`2e126b3e75c55976e7832ddf39475d4f2fe222a7be95b08c9099e369a343792f`.
The level-3 arithmetic report hash is
`78137a414fdadd6f56b765eb81db4b2a493db077840465c51179bb233b3a47b1`.

A subsequent 246-second original-game capture on `f8ccb1d` recorded 250 shader
timing rows and 22 UAM cache hits with the new compiler revision. It was stopped
while compilation continued; the autosave glyph/alpha corruption remained.
Native Remote Stop acknowledged the request and fresh HOME was observed.
The original executable hash and settings were verified/restored afterward.
This is neither a completed game test nor a matched performance comparison.


## Compiler stage timing and staging isolation

Runtime `f1922e8` checks the pending-input flag once before a cache lookup and
skips a second absent-flag open on a miss. Changes between calls still take
effect. Host ASan/UBSan integration checks cover cold/hit calls, live flag
creation/removal, capture cleanup, corruption, capacity and concurrent callers.
Native owned rendering passed 18 cases and 72 exact pixel checks.

The existing `UAM_PHASE_TIMING` row now includes `lock_us`, `flag_us`,
`lookup_us`, `capture_us`, `submit_us` and `total_us`. Submission is included
within `output_cleanup_us`; do not add it again when totaling the phases.
Times include preemption. A bounded original-game run recorded 44 complete
rows: median compile 252,785.5 us, lookup 141,292 us, flag 11,639 us and
submission 357 us. The new-revision cache was cold, compilation continued
when stopped, and the UI corruption persisted. This is no FPS comparison.

For an isolated storage-lifetime comparison, runtime `4c20664` accepts
`/vita2hos/staging-reuse-disabled.enabled` at context creation. It sets the
transient pool's retention limits to zero, preserving GPU-idle retirement,
per-draw snapshots and cache invalidation. Persistent texture caching remains
enabled. `GXM_STAGING_REUSE` records the selected mode. Back up and restore
this flag; changes require a new context/title launch. With reuse disabled,
the native owned guest passed 18 cases and 72 exact pixels, ring guards and
zero process/launch/close results, followed by observed HOME. This validates
the diagnostic mode; it does not yet identify the game's regression cause.


The subsequent same-`4c20664` original-game comparison observed the autosave
screen with reuse enabled and disabled. Native mode logs confirmed each setting;
glyph rectangles and displaced lower-left geometry persisted in both modes.
Transient pool reuse is therefore not the sole cause of this observed defect.
Persistent texture caching stayed enabled. ASLR and warmed-cache populations
differed, and compilation continued in both runs, so this is a visual isolation
result, not an FPS comparison or proof about every vertex artifact. Both runs
were stopped through authenticated native control and fresh HOME was observed.


## Bounded draw-input sidecars

Opt-in draw-state capture now also writes a correlated `.inputs` sidecar.
Decode a pair with `python3 tools/decode-draw-state.py example.draw
--inputs example.inputs --output /private/decoded`. The original `.draw`
format is unchanged. New sidecars use `V2GXI002`, the same epoch/index, and
up to 51 descriptors containing kind, unit, full byte count and stored byte
count, followed by the stored bytes. Texture sources are limited to 128 KiB;
other inputs remain limited to 64 KiB. Legacy `V2GXI001` sidecars remain
readable with their original 64 KiB limit for all inputs. Stored bytes are
charged against the existing shared capture quota before writing.

Inputs comprise validated guest vertex-stream allocation prefixes, the
original index request, and common vertex/fragment uniforms reconstructed
from current CPU state. They are first-metadata-occurrence observations,
not proof of later GPU consumption. Vertex spans are allocation remainders,
not computed indexed-fetch extents. A prefix can omit referenced vertices;
the decoder marks truncation explicitly. Common uniforms describe intended
current values, not readback of a previous PushConstants command. Texture
pixels were omitted by the initial `a980e14` writer; the extension below adds raw texture prefixes. Full replay still needs additional evidence.

The decoder rejects mismatched epoch/index, duplicate kind/unit pairs,
invalid units, inconsistent prefixes, wrong index-request byte counts,
unknown common-uniform layouts and trailing bytes. Independent host checks
cover U16/U32 index formats and twelve malformed sidecars. Native validation
is required before claiming a complete hardware capture/replay path.


Runtime `a980e14` passed the owned 18-case/72-pixel rendering fixture with
capture enabled, with zero native process/launch/close results and observed
HOME. Sixteen saved draw/input pairs recovered from this run's UDP logs passed
the decoder's correlation, extent, index-request and common-uniform checks.
Eleven malformed mutations of an actual native sidecar were rejected. UDP
coverage is incomplete, so sixteen is the validated subset, not a claim that
all generated records were recovered. These checks validate the writer/decoder
path; they do not establish full replay or the cause of game corruption.


A bounded original-game capture on `a980e14` recovered 14 validated draw/input
pairs and 60 shader identities from saved-record logs. All 14 draws matched
vertex hints; all 55 inspected floating attribute ranges were covered by the
saved prefixes, with no nonfinite source values. A 384-index UI draw contained
regular glyph quads. An approximate CPU evaluation of that translated vertex
shader's position expression produced a regular strip; this is neither full
shader execution nor native GPU output validation. Eight of nine referenced
shader identities were replayed through the source translator; one identity
was not recovered. No rendering-equivalence claim follows from translation.

The inspected glyph draw uses an R8_Unorm 1024-by-2048 atlas and a signed-distance
field fragment shader. BC3 decoding therefore is not the immediate format
path for this draw; other assets were not excluded. Atlas pixels and actual
GPU outputs remain to be captured. The autosave glyph/geometry defects were
still visible. Remote Stop and fresh HOME were verified, original settings
restored, and both capture flags independently confirmed absent afterward.
All captured game bytes and generated shaders remain outside the repository.


Raw texture input kind 5 extends sidecars to at most 51 descriptors (19 prior
inputs plus 32 texture slots). Each texture still stores at most 64 KiB;
the shared 32 MiB capture quota is unchanged. Sources must fit a known guest
allocation and the validated mip-chain source span. The decoder requires a
matching active texture slot, successful captured layout, and an exact full
source-byte count. This is raw guest storage, which may be swizzled, tiled,
compressed or contain multiple mip levels; it is not native image readback.
Only texture samples whose complete addressing/filtering footprint is saved
can be reconstructed. Prefixes do not establish atlas-wide pixel correctness.


Runtime `1c0fa6b` passed the same owned 18-case/72-pixel fixture with texture
capture enabled, zero process/launch/close results and observed HOME. Nineteen
recovered draw/input pairs passed the decoder. Three contained complete 1024-byte
texture sources: all 768 texels matched the fixture's known quadrant patterns,
including distinct source phases. This checks native source-byte capture and
mutation snapshots; it does not validate game atlas sampling or GPU image data.


A later bounded game run on `1c0fa6b` recovered 13 validated draw/input pairs,
including raw R8 atlas prefixes. The inspected text atlas is linear R8_Unorm,
1024 by 2048; its saved first 64 rows contain varied distance-field values.
The selected first glyph's linear-filter footprint (columns 48..74, rows 0..27)
is entirely saved. Current native GXP identities and attribute hints match the
prior source-translator replay inputs for both selected stages.

An independent Mesa llvmpipe OpenGL 4.5 execution of those replayed GLSL stages,
with captured vertices, indices, uniform data and texture prefixes, rendered a
shaped first glyph covering 66 pixels. Zero-atlas and full-value controls yielded
0 and 256 pixels. Replacing every uncaptured atlas-tail byte with 255 instead of
0 left the captured-input result byte-identical. This supports the input/atlas
path for that glyph; native screenshots still show boxes. It does not prove
native compiler failure: actual native-generated GLSL text, CPU FP environment,
GPU-consumed bindings and output still need comparison. Mesa is an independent
backend, not a Vita reference. No game-specific rendering override was added.
The game was remotely stopped, HOME observed, original settings restored and
capture flags independently confirmed absent. All game assets remain private.
