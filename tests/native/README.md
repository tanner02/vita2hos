`-DVITA2HOS_SHADER_REPLAY_PROBE=ON` replaces the optional startup math fixture
with a fixed-layout captured-shader replay. It is off in ordinary builds.
The normal `/vita2hos/shader-math-probe.enabled` flag selects this startup
fixture, which exits before loading the guest. Its report uses the existing
`shader-math-probe-v1.txt` path. Do not interpret completion as pixel correctness.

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
