This is an opt-in **native runtime** probe, not a Vita guest. It tests the
installed stdio implementation without changing the Vita executable/modules or
reading/writing shader-cache entries.

After observing the dedicated title closed, back up any existing probe flag
and report. Install the reviewed build and create
`/vita2hos/cache-stream-probe.enabled`. Remove/back up
`cache-stream-probe-v1.txt`, verify absence, then launch. The runtime takes this
branch before executable layout checks or guest launch. Remote Stop remains
available. Remove/restore the flag after observed title closure.

The probe writes twelve pairs of unique owned temporary files, alternating
which mode runs first. Each receives the same 80/16716/5888-byte write sequence.
The baseline uses ordinary fdopen; the candidate uses the cache stream adapter.
The report records actual target newlib buffer sizes. Each file is read back
and compared against the deterministic payload, then removed. Existing files
are protected by exclusive creation. Any operation/buffering/readback failure
rejects the run. The probe returns before launching the game.

```sh
python tests/hardware/cache_stream_probe/verify-report.py PRIVATE_REPORT.txt
```

The verifier checks every pair, actual 64-KiB candidate buffers and 24 readbacks.
Report contents alone establish neither freshness nor installed build identity.
Native result1, exit0 and observed HOME closure require separate evidence.

Timings include open, stream creation, writes and close. Verification reads,
deletion and report writes are outside each timed interval. They are wall times
and include scheduling and SD effects. The files live in the application root;
this does not reproduce large shader-cache directory metadata costs. It is not
an end-to-end shader compilation or game-FPS benchmark. On runtime `b7cc1a2`, all twelve pairs and 24 readbacks passed on Switch.
The probe observed 1-KiB versus 64-KiB buffers and medians 60,339.5 versus
29,260.5 us. Result1 and HOME closure were observed; see
`docs/media-performance.md` for the measured scope and limitations.
