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
to recover `shader.gxp` and `input.json`. The decoder checks exact carrier size,
producer bounds, lower-case hex and embedded GXP size/magic. It retains every
attribute hint and source digest, and performs no shader execution. This proves
captured bytes and hints, not complete GXP semantic validity or guest GPU
equivalence. Preserve raw identities alongside decoded evidence. Commercial
captures are private diagnostic data and must not be committed as fixtures.

Retrieve only filenames from the current epoch and preserve earlier captures.
After observed title closure, restore the flag and verify the original guest,
modules and settings. Do not delete unrelated files or sweep shader caches.
