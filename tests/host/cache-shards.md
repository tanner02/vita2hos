# Shader cache sharding

On Switch, cache stores write to one of sixteen `s0` through `sf` subdirectories selected from the source hash. Desktop stores continue to write flat files. The reader runs on every platform and checks the shard path first, then the legacy flat path. A valid legacy entry remains readable; stores do not migrate or delete flat entries.

Quota accounting is global across the cache root and all recognized shard directories. Each physical owned file counts, including duplicate flat and sharded copies. Scans are serial: read the root, then each recognized shard directory. The native path uses typed directory entries in bounded batches, without recursive 12.5 KiB callback frames or a stat for each child. Only exact `s0`–`sf` directories are scanned. The POSIX scan rejects symlink shard directories.

The cached budget assumes no external cache mutation between scans while it is marked ready. Concurrent external writes or removals can make the in-memory quota view stale. Shard layout changes do not migrate or remove existing flat cache files. Store phase timing has not been measured for this change, and no performance improvement is claimed.

## Focused host fixtures

Run from the repository root. Both commands use AddressSanitizer, UndefinedBehaviorSanitizer, and warnings as errors. The native fixture supplies native filesystem stubs and links the cache source, SHA-1, and pthreads.

```sh
cc -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Itests/host/stubs -Iinclude tests/host/cache_shards_native.c source/uam_shader_cache.c source/vita_sha1.c -pthread -o /tmp/cache_shards_native && /tmp/cache_shards_native
cc -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -Iinclude tests/host/cache_shards.c source/vita_sha1.c -o /tmp/cache_shards && /tmp/cache_shards
```
