# YUV420 texture sampling

With `media-probe.enabled`, the first four native YUV chain requests record
`GXM_YUV_DESCRIPTOR`, including original descriptor words and sampler fields.
These bounded records precede layout rejection and mip-filter normalization.

Linear and linear-strided YUV420P2/P3 textures convert into owned RGBA8 staging
storage before GPU sampling. P2 uses interleaved chroma; P3 uses separate planes.
For P2, `YVU420P2` uses NV12 (UV bytes), and `YUV420P2` uses NV21 (VU bytes).
For P3, `YUV420P3` uses I420 (Y/U/V planes), and `YVU420P3` uses YV12 (Y/V/U).
These format names do not describe the same byte-order convention across P2/P3.
The mappings are explicit in
[vitaGL's native format table](https://github.com/Rinnegatamante/vitaGL/blob/86a0c90141a6b8d68fa458470e41aa297b0abcab/source/textures.c#L1478).
Luma rows use the declared stride
(eight-pixel alignment for ordinary linear textures); chroma height rounds up
for odd heights. P3 chroma rows use half the luma stride. Plane padding is part
of the checked source allocation, and output row padding is zeroed.
Both public base-only mip-count values, zero and one, are admitted. Zero encodes
the descriptor count field as 15; it does not request a YUV mip chain.

Each context has two color conversion slots. Slot 0 defaults to BT.601 limited
range, slot 1 to BT.709 limited range. The typed `sceGxmSetYuvProfile` export
(NID B32917F0) selects any of the four SDK profiles for either slot, outside a
scene. The context defaults, three-argument signature, slot/profile bounds and
within-scene rejection were checked against the user's firmware library using
REA. The immutable analysis copy has SHA-256
`35576cfb02e6277aa6ec644c676ed1a2d3d16079d1ca5b3f29977d40c8083175`.
No firmware code is executed or distributed with this implementation.

Conversion uses 16-bit fixed-point BT.601/709 coefficients with clamping and
opaque alpha. ARM NEON processes eight luma pixels using exactly four chroma
samples; scalar code handles narrow and odd edges. Both paths produce identical
bytes in the owned ARM test corpus. An independent floating-point reference
allows one UNORM8 sample value of rounding difference. These tests establish
the implemented color model, not a pixel comparison with a physical Vita.

Cache identity includes the source YUV format and selected profile. Uploads
always stage converted pixels, including when luma and output happen to have
equal row pitches. Existing GPU retirement and staging-pool ownership apply.
YUV mip chains, nonlinear layouts, gamma modes and YUV422 remain explicitly
unsupported until their layout and sampling behavior have coverage.

`tests/host/gxm_texture_yuv.c` covers both plane layouts, all four format
variants and four profiles, odd sizes, padded strides, protected input-page
boundaries, output guards and failure preservation. The optional
`VITA2HOS_TEXTURE_YUV_PROBE` surface-probe variant adds 130 GPU color checks,
including untouched context defaults, profile changes, source mutation and
within-scene rejection. Native execution is separate evidence from building it.
