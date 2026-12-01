The visible cube guest is version 9. It retains the existing surface, shader,
gamma, depth, stencil, texture and 360-frame animated cube checks. Its VDM,
vertex-uniform and fragment-uniform rings now share one allocation at distinct
page-aligned interior addresses. Four 4096-byte regions filled with 0xa5 surround
the rings. After rendering and cleanup, every guard byte must remain unchanged.

The optional `-DVITA2HOS_INDEX_FETCH_PROBE=ON` variant identifies itself as
draw probe v17 (cube v14). It uses the base suite and cannot be combined with
the optional texture suites. Three additional draws use U16 indices, U32 low
indices and U32 indices above 65535. Both vertex streams and the index array
start at interior allocation addresses with poisoned prefixes. Attribute
offsets are nonzero, position/UV strides differ, and only four nonzero-numbered
vertices contain the expected fullscreen quad. Low vertices remain offscreen
in the high-index case, so truncating to U16 cannot pass. Each draw rotates its
texture palette and checks four framebuffer pixels after `sceGxmFinish`.
Require all three `PASS index_fetch_*` tags and the complete base suite;
`verify-index-fetch.py` checks draw v17 report contents. Compilation alone is
not a hardware pass. These cases do not establish mixed index-source wrapping,
packed shader inputs, instancing or guest buffer lifetime behavior.

On Switch runtime `b7cc1a2`, the draw v17 guest from `5be4308` passed all 48
base/index report tags, including all ten vertex formats and the three new
indexed-fetch cases (12 expected pixel samples). Native exit was zero and
HOME was observed before restoring the original guest/configuration. Report
SHA256: `a927c15c5af2949053bf31430fc49f673bc4d123a93898af910831a2bf06fdcf`.
These simple draws passed; the commercial-game rendering corruption remains
unresolved and needs additional packed-input, shader and draw-state evidence.

`-DVITA2HOS_TEXTURE_GAMMA_PROBE=ON` selects draw v19 (cube v16), using the
base suite without other optional variants. Its 26 additional draws sample
R8/RG8 textures with gamma on red or red/green across linear, strided, swizzled,
arbitrary swizzled and tiled layouts. Strided input rows deliberately equal
the native RGBA row pitch, requiring conversion even when pitches match.
Two additional R8 swizzles check gamma-decoded red routed into output alpha.
Three linear-filter draws distinguish decoding before interpolation from
decoding afterward; a separate RG8 `GR` draw checks opaque alpha alongside
the zero alpha specified by `00GR`.
Nine framebuffer pixels per draw are checked against sRGB-decoded byte values
(128 becomes 55, 64 becomes 13), with one UNORM rounding step allowed. For
RG8 red-only gamma, green must remain 64. `verify-gamma.py` checks the report;
native exit and fresh report provenance must be verified separately. This
does not prove exact Vita gamma transfer curves, mip selection or gameplay.

On Switch runtime `27cbec7`, draw v19 from `51ecb27` passed all 71 base/gamma
tags, including 26 gamma draws and 234 pixel samples, with native exit zero.
Report SHA256: `9da2cc2153e7e7bc54bfe87199379c12f7d0818f3669707cbd6764eef2088e19`.
The initial v18 report failed because its expected RG8 `00GR` alpha was one;
v19 corrects that expectation to zero and separately verifies the opaque `GR`
variant. Both reports are retained in local hardware evidence.

`-DVITA2HOS_PACKED_FETCH_PROBE=ON` selects draw v20 (cube v17), using the base
suite without other optional variants. Six draws compare ordinary F32 inputs
with F32/F16/U16/U8/S8 register inputs. Owned copies of the pinned texture
vertex program change only the position declaration's type/array size and
untyped-PA flag. Two 16-bit array elements or four 8-bit array elements retain
the original F32 declaration's exact byte/register footprint; the unchanged
USSE instructions read the same float register bits after input reassembly.
Separate position/UV streams have different strides, nonzero attribute offsets
and poisoned padding. Multi-location packed inputs also move the following UV
input's native location. Four palette samples per draw verify the result.
This tests bit preservation and register packing, not F16/U8 arithmetic or a
Vita compiler's production of these declarations. Require all six
`PASS packed_fetch_*` tags and the final suite pass; `verify-packed-fetch.py`
checks report contents. A successful build does not establish a hardware pass.

The same guest executable (SHA256
`413ddd20f0e7fff75a590f106415076052991b0ff6f56f8820ac3579317f9617`)
reproduced a failure on runtime `27cbec7`: both F32 cases passed, then F16
register input left the checked pixel at the untouched background, with native
exit one. Runtime `59ffbb3` passed all six cases (24 pixels), all 51 suite tags,
and native exit zero. Its report SHA256 is
`804ccac9421511529c7a7e8e178021a977f94f767b6b60f18ac18e14b3bbed2f`.
This establishes the packed-input regression and fix on Switch; the remaining
commercial-game artifacts need a separate retest.

A successful hardware report must identify `visible_cube v9`, include
`PASS cube_frames` and `PASS interior_ring_buffers_guards`, and end with
`PASS visible_cube`. A built executable or successful import audit does not
establish a hardware pass. Collect the versioned runtime log and check process
exit as well. This owned guest does not establish that a commercial game boots.

Build with the existing CMake project and VitaSDK; the target is
`visible_cube_guest`. `verify-imports.py --sdk <sdk> --build-dir <build>
--variant visible_cube` checks its entry point, import range and runtime exports.
All three guests also run 2x and 4x multisampled color load/resolve preservation
and a return to1x before the draw/cube checks. Each test switches guest buffers
and verifies every pixel in both, including the inactive buffer. Require
`PASS multisample_2x_preservation`, `PASS multisample_4x_preservation` and
`PASS multisample_restore_1x`. These cases do not draw and do not prove sample
coverage, sample positions or antialiased geometry. The other target versions
are surface probe v3 and draw probe v12. New versions require a runtime with MSAA
attachment/resolve support; do not infer a hardware pass from compilation.

The draw and visible-cube variants also draw a near green triangle followed by
a far red fullscreen triangle at each2x/4x/1x mode. Each mode uses a matching
fragment-program variant and render target, with transient depth and no forced
guest depth-plane transfer. Interior/exterior samples check occlusion. Eight
pixels on an oblique edge must contain both red and green after MSAA resolve;
the restored1x pass must contain only a solid red or green at those pixels.
Require `PASS msaa_2x_coverage_depth_resolve`,
`PASS msaa_4x_coverage_depth_resolve` and
`PASS msaa_restore_1x_coverage_depth`. These report lines establish the tested
draw only when observed on hardware. They do not prove exact Vita sample
positions, gamma-correct resolve or commercial-title compatibility.

Do not replace an active game-test payload until its report has been collected.
The guest is a Vita executable for vita2hos, not a directly launchable Switch NRO.

The draw and cube guests also draw a fullscreen textured quad using ten UV
attribute formats: U8, S8, U16, S16, U8N, S8N, U16N, S16N, F16 and F32.
Position and UV use separate streams; each packed vec2 has a nonzero offset and
poison padding. Raw unsigned endpoints are 0/1, signed endpoints are -1/1,
normalized endpoints encode 0/1 or -1/1, and floating inputs encode -1/1.
Four interior samples check the expected clamped texture quadrants. Each case
rotates the palette and starts with a distinctive untouched framebuffer value.
Require all ten `PASS vertex_fetch_<format>` lines plus the existing final cube
and guard passes. These checks cover numeric conversion, signedness, offsets
and stream binding for vec2 inputs; they do not establish packed register,
UNTYPED, vertex-array or matrix input behavior.

Version 8 adds four framebuffer readback checks over a known CPU-written
background: straight alpha, premultiplied alpha, additive blending and R/A-only
writes. Independent alpha factors and distinct background channels distinguish
missing blending from alpha-factor or channel-mask errors. Interior samples
allow two UNORM rounding steps. The first cube frame also calls counted
framebuffer waits for zero and two periods; host tests establish target timing,
while this hardware check establishes import/ABI execution and continued frames.
A complete cube v9 run has 48 PASS tags. These additions require a runtime with
sceDisplayWaitSetFrameBufMulti (1e9f698 or later); the installed abc5a95 lacks it.

Version 9 adds eight color-store clipping cases: unaligned inclusive bounds,
one pixel, an empty rectangle, twelve-bit coordinate masking, full restoration,
BeginScene descriptor snapshot and intersection with tiled region clipping, and depth writes outside the color clip.
Each case checks every pixel of a 64x64 target, including preserved destination
pixels. This is output clipping; rasterizer/depth clipping remains independent.
Requires the color-clip runtime exports and clipped store path, not just 1e9f698.
Partial clipped stores with unequal target/surface dimensions are explicitly
unsupported; full-surface copies retain the existing scaling behavior.


## Optional texture usage batch

Configure with `-DVITA2HOS_TEXTURE_USAGE_PROBE=ON` and build
`visible_cube_guest` to produce visible cube v10 (draw probe v13). The default
option remains OFF, retaining visible cube v9 and draw probe v12. The optional
batch requires the shader-specific texture-usage runtime.

The batch copies all four pinned shader fixtures into one tracked guest
allocation, so runtime metadata extraction can narrow masks rather than taking
the unknown/static-span fallback. It binds unmapped address0x1000 in unused
fragment unit15 and vertex unit15 (descriptor slots15/31). A successful solid
red draw emits `PASS inactive_texture_bindings_15_31`. Those bindings remain
present throughout the remaining cases; neither shader uses them.

In the first texture scene, it binds texture0 while a flat fragment shader is
active and draws. It then activates the sampling fragment shader and draws
again without rebinding the texture or starting another scene. Expected texture
quadrants must survive this descriptor transition; require
`PASS texture_shader_switch_without_rebind`. This validates fragment activation;
vertex coverage here is inactive slot31, not activation of a vertex sampler.

A hardware pass requires a fresh `visible_cube v10` report with all50 checks,
the two new PASS tags, all prior pixel/guard/cube checks, and runtime process0
and cleanup0. Runtime `GXM_TEXTURE_USAGE` logs must show bounded extraction
(mask0 for the vertex and flat-fragment fixtures, mask1 for the texture fragment).
Compilation, import audit and source review alone establish no hardware pass.


## Optional small mip-chain batch

Also enable `-DVITA2HOS_TEXTURE_MIP_PROBE=ON` (requires texture-usage mode).
Visible cube v11/draw probe v14 add four owned-pixel cases after the existing
checks. The expected successful visible-cube report contains54checks. RGBA8
uses a64x8 base, whileBC1/BC2/BC3 use64x32. Each texture has two levels: solid
red base and solid green mip1. The64pixel viewport selectsLOD0; nine interior
samples must all remain red. Pixel failures accumulate across all four formats.
Require PASS texture_mip_rgba8, texture_mip_bc1, texture_mip_bc2 and
texture_mip_bc3, plus all prior tags and clean runtime exit/cleanup. This batch
exercises native tiled mip offsets and staging; build success alone proves no
pixel result. A baseline mismatch is evidence to retain, not a graphics pass.

## Optional texture alpha batch

Enable `-DVITA2HOS_TEXTURE_USAGE_PROBE=ON`, `-DVITA2HOS_TEXTURE_MIP_PROBE=ON`
and `-DVITA2HOS_TEXTURE_ALPHA_PROBE=ON`. Alpha mode requires mip mode and runs only
after successful prior checks. It produces visible cube v12/draw probe v15;
all defaults remain unchanged. A successful visible-cube report has **80 PASS
tags** (54 prior plus 26 alpha cases); draw probe v15 has **77 PASS tags**.

Require both `PASS texture_alpha_<case>_raw` and
`PASS texture_alpha_<case>_blend` for each of these 13 case names:
`rgba8_zero`, `rgba8_partial`, `rgba8_full`, `bc1_opaque`, `bc1_transparent`,
`bc1_1bgr_opaque`, `bc2_zero`, `bc2_partial`, `bc2_full`,
`bc3_eight_interpolated`, `bc3_six_interpolated`, `bc3_six_zero`,
`bc3_six_full`. BC1 transparent uses color0<=color1/selector3; the 1BGR
control requires opaque black. BC2 alpha nibbles are 0/8/15. BC3 tests
240>16 with selector3 (alpha176), and 0<=255 with selector4 (alpha153),
selector6 (zero) and selector7 (full).

One additional tracked 4096-byte texture allocation is reused for all formats;
existing tracked texture shaders and vertex/index storage are reused. An
additional straight-alpha fragment-program variant is released on success or
failure. Each case samples nine interior pixels, first without blending and
then over CPU background ABGR `0x80604020`. RGB factors are source alpha and
one-minus-source-alpha; alpha factors are one and one-minus-source-alpha.
Expected values use independent integer codec/blend arithmetic. Raw samples
must match exactly; blending permits one UNORM8 rounding step per channel.
Pixel failures accumulate across all formats; API errors stop the batch.

This is positive coverage of uniform nearest-sampled alpha blocks, not a
presumed fix for game artifacts. It does not cover varying block selectors,
filtered edges, premultiplied texture data or commercial assets. Compilation
and import audits establish no hardware pixel result; require all prior tags,
all 26 new tags, runtime process0/cleanup0 and a fresh versioned report.


The strict ideal BC3 interpolation checks are diagnostic: native GPUs can
produce different interpolation values. On e5f48ec/Maxwell, the initial v12
run read177 versus ideal176 and159 versus ideal153; the latter also changes
the blend result. These match a published NVIDIA decoder model, but guest
Vita equivalence is unverified. Preserve such failures and report raw values;
do not treat an ideal-value mismatch alone as a runtime regression or silently
widen the thresholds. See the hardware observations for the measured scope.

The mip probe additionally repeats RGBA8/BC1/BC2/BC3 uploads within and across scenes, mutates source pixels in place, and draws green then red source versions into the left/right halves of one queued scene. Require each format tag with `_cache_reuse`, `_cache_mutation`, and `_cache_queued_versions` PASS suffixes in addition to the original tags. These pixel checks verify immutable upload reuse and mutation visibility only when collected from hardware; host cache tests alone do not establish native rendering correctness or performance.


## Optional previous-color gamma roundtrip probe

`VITA2HOS_FRAMEBUFFER_GAMMA_PROBE=ON` requires
`VITA2HOS_FRAMEBUFFER_READ_PROBE=ON`. It adds two owned passthrough draws using
varied initial RGBA8 bytes and explicit NONE/BGR color-surface gamma modes.
The sRGB case uses a half-region clip, with four covered and two uncovered raw
pixel samples per case. RGB preservation allows one UNORM8 rounding unit;
alpha and untouched pixels must match exactly. Reports include actual/expected
samples, maximum RGB difference, and alpha/outside mismatch counts before a
failure. The ordinary probe remains unchanged when the option is OFF.

This is an internal renderer roundtrip contract, not a Vita pixel oracle. A
raw UNORM image load followed by sRGB render encoding can brighten nominal
passthrough regions; the experiment checks that missing fetch/gamma combination
separately from ordinary gamma output and compressed texture sampling. Do not
infer a confirmed renderer fix from this hypothesis. The ON and OFF guests
compiled under Vita SDK GCC 15.2.0 with warnings as errors, and both passed the
66-import source-export/entry validation. The invalid gamma-only option pair
was rejected. Native execution of the new gamma cases is pending console
availability; no runtime gamma behavior has been changed for this test.


Use `python tests/hardware/surface_probe/verify-framebuffer-gamma.py REPORT`
to validate a collected gamma report. It first verifies the entire existing
framebuffer-read suite, then checks the exact contiguous gamma section,
independently computes every expected seed and summary, and rejects reordered,
duplicated, missing, interleaved, malformed, or failed records. Its synthetic
host tests exercise both allowed one-byte RGB rounding and rejection cases.
This verifies report contents; executable provenance, observed process exit,
readback collection, and native execution remain separate requirements.


The first complete gamma trial ran the `a2296ed` owned guest on runtime
`d175e6d`. All preceding framebuffer cases passed. Gamma NONE passthrough
preserved every reported raw sample. Gamma BGR passthrough failed: covered RGB
changed by up to 73 byte values, while alpha and outside pixels remained exact.
A complete paired 64x64 snapshot independently confirmed the varying initial
pattern and unchanged left half; the 2,048 covered right-half pixels matched
raw UNORM loads followed by sRGB render encoding within one byte for every
RGB channel. The native process returned 1 for the regression, cleanup returned
0, and closed HOME was observed. This establishes an owned backend gamma/fetch
roundtrip defect, not Vita equivalence or a game-rendering fix. No renderer
correction was included in this trial. All original payloads and flags and the
normal runtime were restored and verified afterward.


The generic correction appends `color_surface_gamma` at byte 20 of the native
and translated fragment-control block. The GLSL texture-barrier fetch path
uses it to decode RGB with the piecewise sRGB transfer before the guest shader
reads previous color; alpha remains unchanged. Gamma NONE takes the original
branch and skips the decode. The sRGB render view continues to encode output.
The pinned Vita3K checkout remains untouched: CMake generates a validated
uniform-header overlay and translator copy after the existing source patches.
Six real-translator integration tests and native uniform-layout host checks
passed. Executing the generated passthrough GLSL on Mesa preserved a 4,096-pixel
full-range pattern exactly for gamma NONE and BGR; disabling the gamma field
reproduced a 73-byte maximum error. Native corrected-runtime validation is
still required before a hardware fix claim.


### Corrected native gamma/fetch result

Runtime `8a1aaa2` passed the same owned gamma guest that failed on `d175e6d`.
The strict report verifier accepted all 18 existing framebuffer cases (72
samples), both new gamma cases (12 samples), and the ring guards. Native
process result was zero and closed HOME was observed. Independent downloads
of all eight paired captures passed correlation checks. In the gamma-1
half-region draw, the entire varied 64x64 RGBA8 buffer matched the initial
buffer exactly, replacing the previous covered RGB error of up to 73 with
zero differences at all 4,096 pixels. The captured 24-byte fragment-control
blocks also carried the expected gamma float at byte 20 for every pair.

All original guest, module, flag and report paths were restored with exact
readbacks and the controller detached. The corrected normal `8a1aaa2` runtime
was retained; closed HOME was observed again. This verifies the owned gamma
roundtrip correction, not the game's scene, Vita equivalence, or FPS. The
frontend cache revision changed to
`9e2b123d9298f6b39ac8f2e392ec5139fd941c96f26125112968cc7b32643e85`;
the backend revision stayed
`20b5322c6aa10df17c9580b6f68f24919e8109fad2e28ddbb546b4e0ffc3bce4`.
The next original-game launch therefore uses a fresh frontend namespace.

The capture decoder accepts the exact old 20-byte or appended 24-byte
fragment-common payload in both input-sidecar versions. It rejects other sizes
and truncated/trailing data; it does not truncate or synthesize the gamma field.
The optional replay fixture likewise accepts either exact size before creating
a device. Its updated translation unit compiled for ARM32; that compile check
alone is not a new hardware replay result.
