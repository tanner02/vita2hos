# Cache file rename retry

The cache first tries the existing POSIX `rename()` path. Only when that fails
with `EEXIST`, the earlier `stat` found a regular target, and unlinking that
target succeeds does the retry use `uam_cache_rename_known_file_retry()`.
`mkstemp` created and closed the source file, and the target was verified as a
regular cache file before unlink. The helper translates both paths, requires
the same filesystem, and calls `fsFsRenameFile`; translation, cross-device, or
native filesystem errors go back through POSIX `rename()` for the standard
errno and fsdev error handling. It never deletes a file itself.

For the observed EEXIST fallback path, the regular POSIX retries performed a
source `GetEntryType` check before each `RenameFile`; the direct successful
retry skips the second check, reducing that conditional sequence from five FS
operations to four. A failed native retry followed by POSIX fallback can add
an operation instead. This is a bounded metadata-call reduction, not a claim
about storage latency or measured performance improvement.

Run the focused fake-filesystem fixture with:

```sh
cc -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -fno-sanitize-recover=all -Itests/host/stubs -Iinclude \
  tests/host/cache_file_rename_native.c -o /tmp/cache-file-rename
/tmp/cache-file-rename
```

This fixture exercises the helper's routing and error handling. The existing
cache and timing fixtures exercise the POSIX replacement flow separately.
These host checks do not exercise the native filesystem service on hardware.
The full host runner includes the focused fixture.
