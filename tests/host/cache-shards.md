# Shader cache sharding

On Switch, cache stores write to one of sixteen `s0` through `sf` subdirectories selected from the source hash. Desktop stores continue to write flat files. The reader runs on every platform and checks the shard path first, then the legacy flat path. A valid legacy entry remains readable; stores do not migrate or delete flat entries.

Quota accounting is global across the cache root and all recognized shard directories. Each physical owned file counts, including duplicate flat and sharded copies. Scans are serial: read the root, then each recognized shard directory. The native path uses typed directory entries in bounded batches, without recursive 12.5 KiB callback frames or a stat for each child. Only exact `s0`–`sf` directories are scanned. The POSIX scan rejects symlink shard directories.

The cached budget assumes no external cache mutation between scans while it is marked ready. Concurrent external writes or removals can make the in-memory quota view stale. Shard layout changes do not migrate or remove existing flat cache files.

## Native trial observations

The `6782c28` timing-enabled Switch trial produced sharded UAM and GXP files. The host independently read back sample 80-byte `V2SHDC01` headers and validated source and binary SHA-1 values, DKSH data, and identity-derived filenames. Original guest and runtime readbacks matched after the runs; each run ended with remote STOP acknowledgement and observed closed HOME.

The first 60-second run received 53 timing records (UAM 26/32, GXP 27/32); all received records were DONE with error 0 and EEXIST 0. Excluding sequence 1, median temp-open/close/rename times were UAM 68.347/30.802/97.034 ms and GXP 195.973/24.465/84.785 ms. The warm run received 48 records (24 per store), all error 0 and EEXIST 0; medians were UAM 67.035/22.447/69.939 ms and GXP 207.458/24.060/124.077 ms. Of the first 100 received warm-run shader records, 74 were GXP disk hits, showing cache reuse rather than an FPS change. Both runs' 60-second status samples showed no discarded cache jobs or store errors; UDP collection missed some timing records.

The earlier `05b3dd0` trial had EEXIST replacements and used a different workload, header revision, and cache state. These runs do not establish a causal speedup. Rendering asset and geometry defects remain. The full host run stopped at the stale shader host stub; that fixture was corrected in `544f161`, the focused shader test passed under ASan/UBSan, and the remaining suffix passed, so this is not a claim that one uninterrupted full suite passed. The normal timing-OFF `544f161` build was restored with exact runtime and original-guest readbacks, unchanged cache revision keys, timing record text absent from the ELF, detached controller, and observed closed HOME. This restored build was not launched after installation.

## Focused host fixtures

Run from the repository root. Both commands use AddressSanitizer, UndefinedBehaviorSanitizer, and warnings as errors. The native fixture supplies native filesystem stubs and links the cache source, SHA-1, and pthreads.

```sh
cc -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Itests/host/stubs -Iinclude tests/host/cache_shards_native.c source/uam_shader_cache.c source/vita_sha1.c -pthread -o /tmp/cache_shards_native && /tmp/cache_shards_native
cc -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Iinclude tests/host/cache_shards.c source/vita_sha1.c -o /tmp/cache_shards && /tmp/cache_shards
```
