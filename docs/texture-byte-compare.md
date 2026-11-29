# Exact texture snapshot comparison

Texture cache hits still compare every byte of the full source mip chain,
including gaps. The comparison requires no alignment and reads only complete
64-byte and 16-byte NEON chunks before a byte tail. Host builds use a portable
copy-based comparison. Concurrent writes require the same external synchronization
as the previous comparison. Cache ownership, eviction and GPU retirement are
unchanged; checksums or pointer identity do not substitute for content equality.

The runtime enables NEON and softfp for the texture-cache object, using the same
soft-float argument ABI as the surrounding runtime and existing conversion helpers.
No global floating-point ABI change is required.

The owned `tests/hardware/byte_compare_bench` compares this header against the
linked runtime's newlib comparison through `sceClibMemcmp`. On the development
Switch with runtime `bbc2da7`, the aligned uncached 1-MiB median was 5492.625 us
for the baseline and 3001.5 us for the candidate; offset-one results were
15973.625 us and 3058.625 us. Seven paired rounds alternate method order, each
timing eight calls. All 272480 mutation/equality checks passed.

These figures are microbenchmark observations, include baseline import-call
overhead, and use the guest compiler for the candidate. They do not prove a
renderer speedup. Verify the production object's NEON instructions, queued-image
correctness and actual scene timings separately. Host sanitizer and ARM tests
exercise all 256 alignment pairs, lengths 0 through 257, every mutated byte,
and protected pages at span boundaries.
