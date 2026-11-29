Create `/vita2hos/draw-state-capture.enabled` before launching to capture the
first occurrence of each selected CPU pipeline state. Flag presence is cached
at the first check; close/relaunch to change it. Restore its original presence
and contents after testing. Enable `shader-input-capture.enabled` alongside it
when the corresponding GXP inputs are also needed.

`GXM_DRAW_STATE_CAPTURE` logs name `<epoch>-<index>.draw` files under
`/vita2hos/draw-state-capture/`. Each process allows 128 attempts and 32 MiB.
Exclusive creation prevents overwriting earlier captures. Failed writes consume
quota and their key is deduplicated too; partial files remain for inspection.
Deduplication includes program identities, descriptors, blend/viewport/stream
and scissor state and uniform layouts. It intentionally excludes uniform
values and draw counts, so later values for the same pipeline are not captured.

The record contains submission parameters and dirty flags before binding,
creation-time shader input identity hashes, guest/native selected blend state,
opaque SDK color/write/depth/rasterizer bytes, viewport and stream metadata,
used/expected texture masks, current Vita descriptors and derived image layouts.
Texture-layout fields are status, native format, four swizzles, width, height,
source size and mip count; YUV profile overrides are recorded separately.
Raw context SDK states are not necessarily the final effective hardware state
(for example depth/stencil and color masks can be conditionally overridden).

Vertex/fragment SSBO prefixes are copied from the actual CPU staging blocks
after both stages succeeded, immediately after issuing indexed draw commands.
At most 64 KiB per stage is saved, with full/saved sizes retained. These buffers
remain owned by the scene while copied. Shader hashes are retained at creation;
the draw path does not reread GXP memory that the caller might have freed or
reused. A zero identity means the creation input was ineligible/unavailable.

Decode with `python tools/decode-draw-state.py INPUT.draw --output NEW_DIRECTORY`.
It writes `state.json` and two exact uniform prefix files. The decoder validates
the versioned carrier, bounded sizes, identity encoding and layout spans, and
never overwrites an existing output directory. Retain raw records and digests.
No GPU execution, texture pixels, vertex/index payloads, renderer-common uniform
blocks, or GPU-state readback are captured. Successful decoding does not prove
Vita equivalence, shader correctness, draw completion or a rendering fix.

This hook changes the conservatively hashed renderer source, so a new derived
frontend cache revision is expected; do not force compatibility with old
frontend entries. The backend compiler revision should remain unchanged.
Host/ARM and SDK object checks precede installation; native pixel regression
and collected records are separate required observations.
