# Media performance diagnostics

The opt-in `media-probe.enabled` flag enables native wall-clock samples:

- `GXM_YUV_STAGE`: block acquisition, CPU mapping, optional YUV source allocation/copy, conversion/free and flush. `snapshot=0` reports the direct fallback. Compare `copy_us + convert_us` against earlier conversion-only samples.
- `GXM_YUV_CACHE`: allocation, source snapshot copy and cache publication.
- `AVC_PERF`: decoder lock/lookup, picture validation, packet send and frame emission, plus per-decoder call/output counts and elapsed time.
- `MP4_UNIT_PERF`: complete unit operation after its entry trace, including validation, locks, callbacks and existing diagnostics.
- `MP4_READ_PERF`: the actual read callback during unit operations; metadata-only reads do not consume this budget.

Each category shares a process-wide atomic limit of 16 records. It samples the first four calls, calls taking at least 10 ms and every 128th call; AVC can also request a progress sample after one second. Counters continue after the record limit. Restart the title to reset budgets. Diagnostics are disabled when the flag is absent.

Times include scheduling and waits; they are not GPU execution times or game FPS. The first AVC emissions can include pre-existing frame diagnostics. A parent interval may include child diagnostic writes, while each record excludes its own write. Sampling is bounded but still affects an opted-in run. Decode output counts cover `sceAvcdecDecode`, not flush/stop outputs, and elapsed time starts at the first measured decode call. Compare matching scenes and use owned correctness probes before attributing a regression or optimizing a stage.
