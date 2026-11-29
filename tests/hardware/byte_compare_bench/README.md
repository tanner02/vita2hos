# Exact byte comparison microbenchmark

Owned, self-exiting ARM32 guest. No game data is required. Build with `build.py
--sdk VITASDK --output DIRECTORY`; this does not deploy it. Audit the manifest
and use the standard backup, closed-title, readback and restoration workflow.

The report `app0:/byte-compare-bench-v1.txt` contains 272480 equality/mutation
checks, then 84 paired timing records. Cached and CDRAM uncached source blocks
are compared with a cached snapshot, at offsets zero and one, with 4 KiB,
64 KiB and 1 MiB spans. Each measurement repeats eight calls; seven rounds
alternate baseline/candidate order. Both paths must produce the expected sink.
The baseline imports `sceClibMemcmp`, mapped to the runtime's newlib function;
the candidate uses the shared bounded NEON equality header. Timer calls use the
runtime process clock. `verify.py` validates the complete grid and reports medians.

The microbenchmark includes baseline HLE call overhead and uses a guest compiler.
It is not a renderer performance measurement. Check the runtime candidate's
generated instructions and measure an actual scene before claiming a speedup.
The host test separately covers all alignment pairs and protected-page boundaries.
