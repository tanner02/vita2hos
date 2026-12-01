Create `/vita2hos/draw-state-capture.enabled` before launching to capture the
first occurrence of each selected CPU pipeline state. Flag presence is cached
at the first check; close/relaunch to change it. Restore its original presence
and contents after testing. Enable `shader-input-capture.enabled` alongside it
when the corresponding GXP inputs are also needed.

For a bounded pre-draw color diagnostic, the flag may instead contain exactly
`color=<40 lowercase hexadecimal SHA1>` with an optional final newline. The
hash must match a fragment identity in the captured state. Only a new matching
`.draw`/`.inputs` capture can return a color ticket; the ticket reserves its
color sidecar and caller-owned readback scratch against the same 32 MiB quota.
The capture module does not issue GPU commands. The caller must copy the color
target, wait for GPU idle, then write the ticket with the raw RGBA8 bytes.
Successful writes create an O_EXCL `.color` file with `V2GXC001` header,
dimensions, row pitch, format and gamma metadata. A missing `.color` file means
the capture is incomplete; the `.draw`/`.inputs` pair alone is not a color
snapshot.

`GXM_DRAW_STATE_CAPTURE` logs name `<epoch>-<index>.draw` files under
`/vita2hos/draw-state-capture/`. Each process allows 128 attempts and 32 MiB.
Exclusive creation prevents overwriting earlier captures. Failed writes consume
quota and their key is deduplicated too; files created by an incomplete write
are removed, while pre-existing exclusive-create collisions are preserved.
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
The correlated `.inputs` sidecar is versioned independently from `.draw`:
`V2GXI001` records remain readable with their 64 KiB per-input cap, while new
`V2GXI002` records allow up to 128 KiB for raw texture sources and retain the
64 KiB cap for every other input kind. Actual stored bytes count against the
same 32 MiB process quota. This can capture some complete small mip chains;
larger textures remain explicitly truncated.

Presence-only mode captures no GPU execution, framebuffer contents, or
GPU-consumed vertex/index payloads. Optional color snapshot modes below add
raw framebuffer readbacks; they do not capture GPU vertex/index inputs. Common renderer uniforms in the
sidecar are reconstructed from CPU state. Successful decoding does not prove
Vita equivalence, shader correctness, draw completion or a rendering fix.

This hook changes the conservatively hashed renderer source, so a new derived
frontend cache revision is expected; do not force compatibility with old
frontend entries. The backend compiler revision should remain unchanged.
Host/ARM and SDK object checks precede installation; native pixel regression
and collected records are separate required observations.

Runtime `ea13a32` passed the unchanged packed-input Switch fixture (six cases,
24 sampled pixels, 51 PASS tags), followed by native process exit and observed
HOME. Its 25 decoded draw records contained all six creation identities from
the accompanying shader-input captures. Host ASan/UBSan, ARM UBSan and host
TSan checks passed; host/ARM encoded records matched the independent Python
carrier fixture byte for byte. The derived frontend revision changed to
`66ffbfb56bead2bc8567a7df4606d51dba24f6490b35683fcfc30aad307beb38`;
the backend remained `350b7f9d0e052c48ed076aeb4efc5e39fac3314a0ce41acc03d4624c5c0dd548`.

The original game's corrupted UI produced 14 decoded selected states. One
record was absent from the UDP log and recovered by listing only the capture
directory after termination; its epoch/header were checked independently.
All selected states had blending disabled and matching used/expected texture
masks. Creation hashes matched previously captured GXP inputs. Twelve states
selected fragment programs with `FRAGCOLOR_USED`: these require previous
framebuffer color. The current all-false converter feature configuration
initializes that color to zero (`spirv_recompiler.cpp`, `create_fragment_inputs`).
This establishes a missing rendering capability, not a verified complete
explanation or fix for the observed scene. Slot 15 in these captures is a tiny
clip texture, not the framebuffer.

The pinned UAM compiler does not implement fragment interlock: its GLSL-to-TGSI
visitor rejects the interlock intrinsics and its fragment header explicitly
sets the interlock layout to zero. Merely enabling that translator feature is
therefore insufficient. A framebuffer-read backend must also preserve ordering
between overlapping primitives, and requires an owned overlapping-primitive
pixel regression before making game-rendering claims. No blend override was
added. Both temporary capture flags were restored and HOME observed after the
original-game run.

## Native pre-draw snapshot check

Runtime `3ac9af4` ran the owned framebuffer-read fixture successfully (18
cases, 72 reported pixel samples, native process and cleanup both zero).
Seven correlated 64x64 `.color` files contained the initial raw color
`0x100c0804` at all 28,672 pixels. Six captures selected blending that changed
post-draw pixels, so the initial-color readbacks distinguish the queued copies
from post-draw output. All sidecars passed the strict header/correlation reader.
Original guest, flags and reports were restored and closed HOME observed.
This verifies those owned snapshots, not game rendering or Vita equivalence.

`tests/host/test_color_capture_lifecycle.py` compiles the actual production
lifecycle helper block against host hooks with ASan/UBSan and warnings as
errors. It covers unsubmitted retention, clear-and-abort before a later
submission, independent contexts, destroy, terminate and queue-error retention.
These are host lifecycle checks; native queue-error and abort injection were
not performed. Writer quota/filter/ticket tests and decoder/CLI tests are
separate from GPU ordering verification.

## Paired before/after draw color snapshots

The exact flag `color-pair=<40 lowercase fragment-identity SHA1>` (optionally
followed by a newline) requests a raw snapshot before and after each newly
selected eligible draw. The existing `color=<SHA1>` mode remains pre-draw only.
Both require a supported single-sample RGBA8 attachment, gamma mode 0 or 1,
matching dimensions, and a successfully written `.draw`/`.inputs` pair.
Snapshots surround all primitives, instances and disjoint scissors belonging
to the selected guest draw, rather than the whole scene. The post-copy is
queued after those commands and before subsequent draws.

An optional `,skip=N` suffix on the paired flag skips the first N eligible
unique metadata attempts matching the identity, with N in 0..127. Repeated
metadata does not consume another skip. Skipped attempts still save ordinary
CPU records and charge their normal quota. Failed write attempts retain their
attempt/dedup/skip charge, as in ordinary capture. This selects a later draw
without increasing the global budget or embedding a program identity in code.

A paired ticket reserves both 48-byte headers, both raw payloads, and both
aligned scratch spans within the existing combined 32 MiB/128-attempt process
limit. Insufficient color budget falls back to the CPU pair. Each pending
capture uses one owned allocation with separate aligned before/after regions.
The ordinary path gains no GPU readback, scratch allocation, or extra wait.
Both files are written only after existing queue-idle retirement. Aborted
unsubmitted commands are cleared before scratch is freed; queue-error nodes
remain retained until process exit. Missing files mean an incomplete capture.

The `.color` file retains magic `V2GXC001`. The new `.after-color` file uses
`V2GXA001` and the identical 48-byte little-endian header and raw row layout:
magic[8], epoch u64, index/width/height/pitch/format/gamma/bytes/reserved u32.
Format is 1 (raw RGBA8), reserved is zero, gamma describes render-attachment
access only. No flip or gamma conversion is applied to either payload.
Exclusive file creation and exact issued-ticket checks protect existing data.

Decode a pair with `python tools/decode-draw-state.py sample.draw --inputs
sample.inputs --color sample.color --after-color sample.after-color --output
NEW_DIRECTORY`. The CLI requires both color roles, validates matching layouts
and correlation before creating the output directory, and writes `color.bin`
and `after-color.bin`. Successful decoding alone does not prove producer
ordering, GPU completion, Vita equivalence, or that CPU texture/vertex snapshots
match GPU-consumed inputs. Compare live post-draw pixels against a replay using
that same pair's CPU inputs and initial framebuffer.

The `d175e6d` paired implementation passed 25 capture writer modes, 12 extracted
production lifecycle cases, and 10 color decoder/CLI tests, plus its ARM32
native build/package checks. Its first owned native run reported saved before
and after files, then the console became unreachable over both ping and the
control service. The reports and snapshot bytes have not yet been collected;
there is no paired native pixel-validation result or verified exit from that
run. The original guest/runtime/flags remain backed up for restoration after
closed HOME is observed. Do not treat the save log alone as proof of pixel
ordering, a Vita result, or a rendering fix. Instrumentation also changes timing.


After network recovery, closed HOME was observed and the surviving first
passthrough draw's `.draw`, `.inputs`, `.color`, and `.after-color` files were
collected. Both strict-decoded 64x64 pixel buffers contained the initial
`0x100c0804` at all 4,096 pixels. The recovered report was incomplete and had
corrupt trailing bytes; it stopped during that first passthrough case. The
reason for interruption is unknown. Equal before/after passthrough values do
not distinguish phase ordering, so this remains a partial observation and the
changed-output paired regression must be rerun before live-game conclusions.


A fresh `d175e6d` retry with the owned gamma guest completed all 16 original
framebuffer-read cases and both refused polygon-mode checks before reaching
the new gamma regression. Eight complete pairs were downloaded and strictly
decoded. Independent full-buffer checks for the passthrough and U16/U32
six-index draws confirmed 4,096 initial `0x100c0804` pixels before each draw;
the two changed-output draws had `0x40302010` at all 4,096 pixels afterward.
Those changed draws distinguish before/after command placement and show that
the post snapshot includes both primitives. Four additional partial captures
changed 1,128 pixels, and the gamma half-region capture changed 2,048.
This verifies the owned queued snapshots, not live guest GPU input identity.
The run then failed the intended gamma roundtrip regression, exited with
process result 1 and cleanup result 0, and returned to observed closed HOME.
All original payloads, flags and reports and the normal runtime were restored
with exact guest/runtime/modules downloads; the controller was detached.
