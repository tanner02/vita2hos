# Cache store phase timing

Native builds can opt in with `-DVITA2HOS_CACHE_STORE_TIMING=ON`. The default
is off. The option instruments only the UAM and GXP cache store implementations
and emits one compact `CACHE_STORE_TIMING` UDP netlog record for each of the
first 32 store attempts per implementation. The record contains no path,
revision, identity, source text, or cache bytes. Timing stops before the record
is formatted and sent.

`phase_ns` is a comma-separated array indexed by `UamCacheStorePhase` from
`include/uam_shader_cache.h`: idle, validate, mkdir, scan-open, scan-read,
scan-stat, scan-close, temp-open, write, close, rename, done, failed. Repeated
scan-read and scan-stat intervals accumulate in their respective slots. The
record also includes the number of scan-read and scan-stat intervals, final
phase, error value, and `eexist` count for replacement fallback.

These are elapsed wall times and include scheduler delays. They do not measure
CPU time or isolate SD latency. The existing cache stream adapter uses a
64 KiB stdio buffer, so `write` can mostly measure buffer population while
`close` includes draining that buffer to the filesystem. Do not interpret
`fwrite` phase time alone as backend write cost.

Host coverage for the real store hooks uses a deterministic injected clock and
record sink:

```sh
cc -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -fno-sanitize-recover=all -Itests/host/stubs -Iinclude \
  tests/host/cache_store_timing.c source/vita_sha1.c -o /tmp/cache-store-timing
/tmp/cache-store-timing
```

The record is bounded below 512 bytes (410 bytes for maximum-width fields),
and its accumulated durations saturate instead of wrapping. UDP delivery is
best effort; missing records must be reported. Host tests do not establish
native phase timings. The full host runner also includes this fixture.


