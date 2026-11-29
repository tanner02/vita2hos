Create `/vita2hos/shader-input-capture.enabled` before launching the dedicated
runtime to capture exact shader translation inputs. Presence is checked once,
at the first eligible identity call; changing the flag requires a new process.
Preserve the original flag contents or absence and restore them after testing.

The wrapper calls the existing identity producer and returns its exact text
unchanged. Only the renderer call is redirected; the wrapper calls the original
function without an alias. No shader translation or cache-format inputs change.
Confirm both derived compiler revisions and actual native object bindings when
building a capture runtime. Host tests alone do not prove native integration.

Files are placed in `/vita2hos/shader-input-capture/`, named
`<16-hex-native-epoch>-<4-digit-index>.identity`. `GXM_SHADER_INPUT_CAPTURE`
logs include that epoch/index, guest program address, identity length and save
result. The program address can correlate with shader timing records; capture
alone does not prove the program was bound for a particular draw.

Each process permits at most 256 attempts and 32 MiB of identity bytes. Failed
attempts consume both quotas. Exclusive creation prevents overwriting existing
files; partial/empty files remain for inspection. The original identity is
returned on every capture failure. Native Stop can close a process during a
capture; reject incomplete output rather than interpreting it as a shader.

Use `python tools/decode-shader-input.py INPUT.identity --output NEW_DIRECTORY`
to recover `shader.gxp`, `input.json` and `attributes.tsv`. The decoder checks exact carrier size,
producer bounds, lower-case hex and embedded GXP size/magic. It retains every
attribute hint and source digest, and performs no shader execution. This proves
captured bytes and hints, not complete GXP semantic validity or guest GPU
equivalence. Preserve raw identities alongside decoded evidence. Commercial
captures are private diagnostic data and must not be committed as fixtures.

The pinned host shader integration tool can replay these hints with
`shader_integration --single shader.gxp output.glsl --hints attributes.tsv`.
Hint order and the runtime stage name are preserved. The ordinary `--single`
corpus mode intentionally supplies no hints; do not use that mode to claim an
exact replay of captured vertex inputs. Translation alone is not a GPU pixel
or rendering result.

Retrieve only filenames from the current epoch and preserve earlier captures.
After observed title closure, restore the flag and verify the original guest,
modules and settings. Do not delete unrelated files or sweep shader caches.

Runtime `d61f21e799e4ae3d500f7cf9c5c07cc6210690b9` passed the unchanged
packed-input GPU fixture with capture enabled: all 51 checks, six eligible
vertex-input captures, clean native exit and observed HOME. All six inputs
decoded, and two matched existing compiled-cache identities byte for byte.
Native object checks verified the wrapper/original call path and unchanged
frontend/backend revisions (`3f860654...` / `350b7f9d...`).

A separate original-game run captured 147 distinct identities (3 vertex,
144 fragment), totaling 260,437 bytes, with contiguous indices and no observed
capture failures. Every input replayed with its exact hints and runtime flags;
the results contained 135 distinct GLSL outputs. Four selected outputs matched
existing native UAM cache source bytes, including the vertex program with
SDF-labelled parameters and a subsequent fragment program. This establishes
replay fidelity for those comparisons, not Vita shader equivalence, correct
draw state, or a rendering fix. Capture does not prove a program was bound for
the affected draw. The autosave screen remained corrupted. Native Stop and
fresh HOME confirmed closure; the original guest/configuration and capture
flag presence were restored and verified. Proprietary captures remain outside
the repository.
