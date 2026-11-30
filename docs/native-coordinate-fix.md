Standalone UAM uses native upper-left coordinates and forces that fragment
origin during frontend compilation. Its imported Mesa translator nevertheless
retained desktop framebuffer Y-transform state for vertical derivatives and
interpolation offsets. There is no desktop GL state updater to fill that
constant. In the observed native build, both a direct Y derivative and one
through packed-half intermediates evaluated to zero, at optimization levels
0 through 3. The corresponding X derivatives were correct.

The build-owned TGSI translator now emits native vertical derivatives and
interpolation offsets directly. The preparer checks the complete normalized
SDK source hash, and CMake removes the original archive member before adding
the replacement object. The installed SDK remains unchanged. The backend cache
revision includes the source, preparer, generated expression enum, and build
inputs, so binaries compiled with the old semantics cannot be reused.

The original host frontend fixture requires a 16-byte unresolved state buffer
for each tested operation. With the patch, ordinary/coarse/fine Y derivatives
and interpolation offsets retain their TGSI operations and need no state
buffer. Address/undefined checks passed with explicit exclusions for known Mesa
list-sentinel vptr checks and upstream leaks; this is not a leak-freedom claim.

Runtime `30b1aca` passed the entirely owned, full-screen native derivative
oracle. Four optimization levels each produced 522,240 exact RGBA pixels of
`(191,191,191,191)`, checking derivative sign and magnitude in both axes, directly
and through packed-half intermediates. The separate magenta coverage control
also passed every pixel, and all output guards passed.

The ordinary build, with the replay option disabled, also passed the unchanged
draw v22 regression: 18 cases, including 72 exact pixel checks and the two
expected polygon-mode refusals. Guest exit, native launch return, and process
closure all returned zero. HOME was observed before restoring the original
guest and settings by exact readback.

A separate private first-glyph replay used the exact native-generated shaders,
captured vertex/uniform inputs, and a bounded atlas prefix. Before the fix it
produced a hard 33-pixel glyph at one brightness level. Afterward all four
optimization levels produced the same smooth 66-pixel glyph. Compared with
Mesa's upper-left reference, only 15 channel bytes differ, each by one level.
The unfetched atlas tail did not affect the reference replay. This establishes
the missing-smoothing correction for that draw, not complete game rendering
or Vita equivalence. Native interpolation-offset pixel coverage remains a
separate requirement; the current offset regression checks frontend semantics.

The original game subsequently reached its autosave screen with the ordinary
runtime. Text smoothing improved, while light asset boxes and displaced
geometry remained. No FPS improvement is claimed from this correction.

The replay fixture is an explicit build option, disabled in ordinary builds.
It exits before loading the guest and contains no game shaders or assets.
See `tests/native/README.md` and `tests/uam/README.md` for reproduction.
