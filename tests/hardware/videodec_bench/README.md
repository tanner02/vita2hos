# Owned full-resolution video benchmark

Build with VitaSDK and host FFmpeg/libx264:

`python3 tests/hardware/videodec_bench/build.py --sdk /path/to/vitasdk --output /path/to/private-build`

The generated guest embeds original 960x544 testsrc2 AVC, 30 frames at 30 fps,
with B frames. FFmpeg's public Annex B filter supplies packet bytes; a separate
decode supplies complete planar YUV FNV32 references and 32 floating-point RGB
sample references per frame. Timestamps are checked for every returned frame.
RGBA samples allow one unit of rounding. Hashes are regression checks, not
cryptographic proof of pixel identity. No game data is included.

The guest repeats planar YUV and RGBA twice each through the shared Vita API,
drains delayed frames, checks guards, deletes the decoder, terminates the library
and exits. It writes `app0:/videodec-bench-v1.txt`. The builder audits all 13
library-scoped imports, validates the guest ELF and records source/fixture hashes.

Each METRIC line has seven hexadecimal fields: format, replay, decoded frames,
sum of decode/stop API microseconds, largest API call, validation microseconds,
and total loop microseconds. Timing uses `sceKernelGetProcessTimeWide` outside
the calls. Validation, initialization, flush, report I/O and rendering are excluded
from API time; descriptor setup and validation are included in loop time. There
is no report I/O within the measured loop. `verify.py` validates report contents;
freshness, runtime identity, process exit, cleanup and HOME need external evidence.
CPU clocks are not measured. This short workload does not prove sustained game
performance, audio/video synchronization or all AVC stream compatibility.

`tests/host/videodec_bench.c` runs the same guest source against the real host
decoder/provider with mocked file/process calls. Build as for the existing
`videodec_probe.c` harness, replacing its source and generated-header include path.
Host timing is source-model evidence, never Switch timing.

Native baseline on runtime `0bec0f1`: both 30-frame replays passed in each format,
with process0, cleanup0, observed HOME and restored original guest. Planar API time
was 443868/443403 us (14.796/14.780 ms per frame); RGBA was 970238/970460 us
(32.341/32.349 ms per frame). These are decoder API times, not gameplay FPS.

With shared RGB chroma-product reuse in `9eccf9b`, the identical guest/fixture
passed again: planar 444685/444165 us; RGBA 900885/901087 us. Mean RGBA API
time fell 7.15%, from 32.345 to 30.033 ms/frame. Planar time changed +0.18%.
Both runs had fresh reports, matching runtime identities, process0, cleanup0,
observed HOME and original-guest readback restoration. Clocks were not sampled;
this paired short-workload result is not a sustained-performance guarantee.

The integer NEON RGBA path in `75f564e` passed the identical native workload:
planar 443675/442404 us; RGBA 585497/585841 us. Mean RGBA API time was
19.522 ms/frame, 35.0% lower than `9eccf9b` and 39.6% lower than `0bec0f1`.
The five-format small-frame native probe is a separate correctness check;
native benchmark freshness/process/cleanup evidence is still required.
