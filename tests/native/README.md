`-DVITA2HOS_SHADER_REPLAY_PROBE=ON` replaces the optional startup math fixture
with a fixed-layout captured-shader replay. It is off in ordinary builds.
The normal `/vita2hos/shader-math-probe.enabled` flag selects this startup
fixture, which exits before loading the guest. Its report uses the existing
`shader-math-probe-v1.txt` path. Do not interpret completion as pixel correctness.

When the ordinary math-probe build is enabled, the exact flag contents `bc3`
or `bc3\n` select an owned BC3 sampling diagnostic. Missing flag behavior and
the existing `opt=0` through `opt=3` packed-half modes are unchanged. The BC3
mode generates eight 16-byte BC3 blocks for a 16x8 image; it uses both alpha
endpoint orderings, every alpha selector, varied RGB565 endpoints, and distinct
block positions. It exercises production linear and swizzled texture layouts
and packing, then uploads packed bytes to native tiled BC3 images with the
same buffer-to-image transfer geometry and one-GOB selection rule as the GXM
upload path. Four passes sample linear/swizzled UNORM and sRGB layouts at
nearest texel centers into an RGBA8 target with blending and depth disabled.

The host oracle decodes the owned BC3 blocks independently of the GPU path.
BC3 alpha endpoints, zero, and full alpha remain exact. For interpolated
components, the acceptance interval uses the [D3D 11.3 Functional Spec
BC1–BC5 interpolation tolerance](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm#ErrorTolerance):
`1 + 0.03 * endpoint_range` in encoded byte units. RGB endpoint range is the
maximum of the original RGB565 normalized span and the promoted UNORM8 span;
alpha uses its 8-bit endpoint span. RGB reference values use the promoted
UNORM8 palette; alpha interpolation uses the fractional endpoint ratio. The
interval is clamped, then widened by half a byte for final RGBA8 round
quantization. sRGB RGB adds one encoded UNORM8 ULP before applying the standard
sRGB transfer monotonically; sRGB alpha is unchanged. UNORM RGB endpoint
selectors remain exact, while sRGB RGB endpoints use the conversion interval.
The interval is specified from format precision, not fitted to readback pixels.
The report separates ideal-decoder
`ideal_max_delta` from `bound_violations` and includes the first violating
pixel. Interval consistency is not proof of Vita bit-exact equivalence or full
BC conformance. Each actual 512-byte RGBA readback is saved as
`/vita2hos/bc3-probe-result-0.rgba` through `bc3-probe-result-3.rgba` after
its fence completes; preserve and restore any files already at those paths.
The host fixture also checks fixed BC3 vectors and linear versus swizzled pack
order.

In the recorded strict-oracle UNORM pass 0, the saved readback had 60 pixel
mismatches and an ideal-decoder maximum delta of 5. Offline evaluation of that
same readback against the spec-derived component intervals found zero bound
violations, zero endpoint errors, and zero reference-zero/full errors. This was
an offline analysis of the old run, not a rerun using the corrected diagnostic.

This diagnostic contains only generated data and tests native compressed
sampling, upload, and readback. It does not exercise the HLE draw path or
validate captured/game assets. `tests/hardware/surface_probe/texture_alpha_probe.c`
is a separate HLE-layer alpha fixture. A BC3 diagnostic pass is not a game fix
or a performance result. A GPU fence timeout retains live allocations until
the diagnostic process exits; reports are written to the same probe report.

This diagnostic separates native compiler/GPU execution from the HLE draw path.
It contains no game shaders or textures. Privately prepare these exact files in
`/vita2hos/native-replay/` from validated captures:

| File | Required layout |
| --- | --- |
| `vertex.glsl`, `fragment.glsl` | GLSL 430, each at most 3 MiB |
| `vertex.bin` | Four vertices, 56-byte stride, float4/4/4/2 at locations 0–3 |
| `indices.bin` | Six U16 indices, all less than four |
| `vertex-uniform.bin` | 208-byte vertex SSBO at binding 0 |
| `vertex-common.bin` | 36-byte vertex UBO at binding 2 |
| `fragment-common.bin` | 20-byte fragment UBO at binding 3 |
| `atlas.bin` | 1024×2048 tightly packed R8, repeat, linear, RRR1, texture 0 |
| `clip.bin` | 2×2 tightly packed R8, clamp to edge, linear, RRR1, texture 15 |
| `expected.bin` | 960×544 tightly packed RGBA8 reference |

Vertex data, indices, uniforms, dimensions, and shader bindings must be checked
by the fixture preparer. This is a constrained diagnostic, not a general draw
replayer. It currently checks extents and index bounds, not shader semantics.
Missing or malformed inputs fail before submission. Only use trusted shaders.

Pass 0 draws a constant magenta coverage control with the captured vertex shader.
Passes 1–4 execute the fragment source at optimization levels 0–3. Each pass
starts from transparent black and reads that same attachment at image binding 0.
The two triangles are ordered with primitive/image barriers. Blending and depth
tests are disabled. Results are saved as `result-0.rgba` through `result-4.rgba`.
Reports count visible pixels and byte differences against both reference row
orientations, with an output guard check. A difference is evidence to investigate,
not automatically a compiler defect: state, precision, and reference conventions
also matter. GPU timeout retains live resources until native process termination.

Keep captured shaders, uniforms, vertex data, textures, and results private.
Restore probe flags and the ordinary runtime after the experiment.

For an entirely owned derivative oracle, run `python tests/native/prepare-derivatives.py
--output /private/new-fixture`, then upload its files to the fixture directory.
Its full-screen quad checks the sign and magnitude of X/Y derivatives, directly
and through packed-half intermediates. At the native upper-left convention,
all four shader result channels must be 191 at every covered pixel at each
optimization level. The coverage control must be full-screen magenta.
