# Remote stop during development

Create `/vita2hos/host-control.enabled` before launching vita2hos to enable
native UDP control, preferring port 28772. If that port is occupied, an exclusive
ephemeral port is used; always use the port in the published metadata. Without
this opt-in file no listener starts.
Each launch generates a new 128-bit random token and atomically publishes
`/vita2hos/host-control.json`. Retrieve this file through authenticated SD access,
such as sys-autopilot, and keep it private.

Request a stop with:

```sh
python tools/remote-stop.py --host SWITCH_IP --status-file PRIVATE_STATUS.json
```

The client sends an exact, token-bearing request. Wrong tokens, malformed
requests and previous-launch tokens are ignored. The independent native worker
sleeps in `poll` between requests; it does not poll the SD card or require guest
input, callbacks or cooperative scheduling. It runs above the guest main's
normal native priority so a busy guest cannot starve it.

This ends the entire native title through the existing AM self-exit handshake,
without running guest callbacks or partial GPU/module teardown. It is intended
for stuck development sessions and can abandon in-progress guest work. The
stop path avoids file writes and the runtime logger lock. It still requires
the native control thread, network service and AM handshake to be functioning;
it is not an external kernel process manager.

An acknowledgement means the stop request was accepted. Verify that HOME shows
the title closed before replacing its runtime or guest files. Forced exit can
leave a stale status file; its presence never proves that a title is running.
Normal completion removes the status file. Runtime restarts rotate the token,
so retrieve fresh metadata after each launch or address-layout retry.

The outgoing control worker and status file retire before requesting a layout
restart: a successful restart need not return to run subsequent cleanup.
When control is explicitly enabled, a setup failure ends the native title
before guest launch instead of leaving an uncontrollable guest running. Socket
initialization result and setup errno are logged to distinguish network startup
failures from control setup errors. These changes require native relaunch/stop
validation in addition to the real-UDP host tests.

Runtime `05f6de4` passed two original-game relaunch/stop checks. The first
reached a compatible layout after six restarts. The second trace delivered
retry requests through attempt 18, but its final compatible-count row was
missing, so an exact second-run total is not claimed. Both reached the
autosave screen with working stop control. An invalid token and then the
previous launch's token were rejected against the active endpoint; valid
tokens were acknowledged, followed by actual HOME closure in both runs.
Metadata was fetched again after the guest-execution marker to avoid caching
an outgoing process's token. Native occupied-port and network-failure injection
remain untested; the occupied-port fallback has real-UDP host coverage.

Read-only cache counters can be queried using the same private metadata:

```sh
python tools/remote-cache-status.py --host SWITCH_IP --status-file PRIVATE_STATUS.json
```

The authenticated `V2HOS-STATUS/1` request never waits for the cache mutex. If it
cannot acquire it immediately, it replies `busy:true`; STOP does not acquire
that mutex at all. A successful snapshot includes queue size, accepted jobs,
writer attempts, pending hits, disk reads, startup/wait results, foreground
scope depth, and elapsed nanoseconds since the last foreground scope ended.
`completed` counts write attempts, not durable successes. While a foreground
scope is active, elapsed time is not a quiet period. These counters diagnose
scheduling versus persistence failures; cache-file validation is still needed.

Every status reply, including `busy:true`, also contains `uam_store` and
`gxp_store` objects with `phase`, `scan_entries`, `owned_entries`, and `error`.
These progress values are read through lock-free atomic getters, outside the
queue mutex. Each field is an independent atomic read, so neither object is a
coherent snapshot. `phase` values map to: 0 idle, 1 validate, 2 mkdir, 3 scan
open, 4 scan read, 5 scan stat, 6 scan close, 7 temporary open, 8 write, 9
close, 10 rename, 11 done, and 12 failed. `error` is zero for no error, an
errno value for system failures, or a high-bit logical rejection code. Store
progress reports the most recent store activity and does not establish that a
write reached durable storage.

Runtime `9e7bb38` exercised this query during the original game's shader work.
Samples observed the UAM store processing metadata for 2,534 existing entries,
then the GXP store scanning 3,291 entries. Both eventually reported DONE.
The following 120-second sample window kept the completed-attempt counter at
two while the queue grew from 200 to 622 jobs. No active write was observed in
that window, and every sampled foreground-scope depth was one or two. This
supports investigating both scan cost and continued writer deferral; discrete
samples cannot prove the state between observations. No FPS improvement is
claimed. Native stop was acknowledged and actual HOME closure was verified.

The owned `tests/hardware/host_control_probe` guests exercise a CPU busy loop
and normal completion. Hardware verification must show rejection of an invalid
token, a valid stop returning to HOME, token rotation on relaunch, and clean
normal completion with the status file removed. Host tests do not establish
Switch execution or native AM behavior.

Runtime `4633917` replaces native POSIX enumeration plus one stat per entry with batches of 16 native directory entries, using the returned file type and size. It resolves the mounted filesystem through fsdev, keeps its borrowed handle open, consumes short batches until a zero-entry read, and retains the existing ownership filters, temporary-file cleanup, quotas and atomic replacement. Desktop enumeration and the writer's 250 ms quiet policy are unchanged. The native-path host fixture covers short batches, metadata totals, cleanup, malformed counts/names, overflow and service failures under ASan/UBSan; it observes no per-entry stat calls.

On the original-game console run, the first successful status sample observed both stores idle. The UAM store first reported DONE two seconds later, and both stores reported DONE four seconds after that initial sample, with 2,534 and 3,291 owned entries and no reported errors. These are polling bounds including scheduling and writes, not exact scan durations or an FPS measurement. Later samples still showed queued work accumulating with foreground scopes active; faster enumeration does not resolve that separate deferral issue.

Runtime `7f107a3` prefers the normal 250 ms quiet path, but permits one write when the oldest queued job is two seconds old, with a two-second cooldown after a forced write completes. This allows progress during overlapping foreground scopes. Deterministic host tests cover age eligibility, cooldown measured after completion, ordinary quiet draining, and shutdown discarding an aged queued job while retaining ownership of an active write.

In a 180-second original-game capture, accepted jobs increased from 79 to 689 and completed attempts from 11 to 86; pending jobs still increased from 68 to 603. No store error was reported. After remote stop and observed HOME closure, two sampled GXP files matched the new frontend revision and passed exact size, identity and binary checksum validation. This establishes persistence for those files, not all completed attempts. The conservative cooldown still cannot keep up with this workload. Rendering defects remained visible; workload and cache-state differences prevent an FPS or causal compiler-latency claim.

Runtime `00041ab` keeps the two-second oldest-job threshold and reduces the forced-write cooldown to 250 ms after backend completion. STATUS adds optional `backend_write_ns`, `backend_write_max_ns` and `forced_attempts` counters. The total is saturating backend-call wall time measured before reacquiring the queue lock; it includes scheduling/preemption and all store phases, so it is not isolated SD latency or CPU cost. Forced attempts count completed forced calls, not successful durable writes. Replies are bounded to 1,024 bytes; the client accepts older replies without these optional counters and rejects malformed counters when present.

An original-game capture observed completed attempts increasing from 86 to 354 over 178 sampled seconds, while pending jobs increased from 114 to 372. Backend wall time increased by 110.974 seconds across those 268 attempts, about 414 ms per attempt; the maximum reported call was 2.139 seconds. Store snapshots reported no error. A repeat launch of the same installed runtime, with unchanged cache keys, recorded disk hits for all of its first 100 logged shaders, compared with 34 of the first 100 on the preceding launch. The repeat log contained 212 disk hits among 379 shader timing rows. This demonstrates reuse of saved compiled shaders; UDP loss, different workload/cache states and remaining rendering defects preclude an FPS claim. Both runs ended with acknowledged remote stop, actual HOME verification, exact runtime/original-guest readback and controller detachment.

Runtime `9269bcf` exposed an ARM32 SDK defect while querying writer affinity: the linked `svcGetThreadCoreMask` stub restored only eight of twelve saved stack bytes and clobbered R4. Its diagnostic values are invalid. Runtime `4200516` uses a project-owned bridge that preserves SP, LR and callee-saved registers, returns the full 64-bit mask, and leaves outputs untouched on failure. The original SDK remains unchanged, and the broken vendor symbol is absent from the linked runtime. The opt-in [ARM32 ABI fixture](../tests/host/native-svc-abi.md) executes actual object or linked-ELF instructions with mocked kernel results, including the original vendor stub as a negative control. A separate linear stack scan found this one imbalance among 93 SDK stubs; it does not establish full ABI or syscall-marshalling correctness for those stubs. The new query does not establish a cause for earlier rendering glitches.

Runtime `32d1720` exposes the startup CPU snapshot as an optional `writer_cpu` object in nonbusy STATUS replies. It contains `sampled`, `current`, `preferred`, `affinity`, `allowed`, `affinity_result` and `allowed_result`. Queries run once outside the queue lock, then the snapshot is published under that lock. `current` is an instantaneous startup sample; consumers must check `sampled` and query results before interpreting masks. Busy replies may omit the object, and the client accepts older replies without it. The largest supported reply still fits the 1,024-byte limit.

Native STATUS reported `current=0`, `preferred=0`, `affinity=1`, `allowed=7` with both query results zero. This confirms the writer was restricted to core 0 while the process permitted user cores 0–2. In a 58.001-second observed baseline, completed attempts increased from 110 to 188 while pending jobs increased from 219 to 330. Backend wall time averaged 495.556 ms per completed attempt. No affinity or priority change was deployed in that run; these measurements do not isolate storage cost or establish an FPS effect. Remote stop, actual HOME closure, exact payload readbacks and controller detachment were verified.

Runtime `fae9684` optionally configures the background writer before starting it: it intersects the process-permitted mask with user cores 0–2, prefers the highest eligible core, and permits migration across the whole eligible mask. Priority remains 59. Query, empty-mask or setter failures leave the default-created thread available to start. An owned ARM32 setter bridge preserves the full 64-bit mask. Host tests cover masks 7/15/5/2/1, empty eligible mask, query/set failure and successful cache work on every fallback. STATUS adds optional `writer_cpu.set_result`; zero includes skipped/no-change cases, so the queried effective mask remains authoritative.

Native STATUS confirmed preferred core 2, affinity 7, allowed mask 7 and all query/set results zero; the instantaneous startup core was 1. In a 57.999-second sample window, completed attempts increased from 9 to 90 while pending jobs increased from 21 to 152. Backend wall time averaged 460.475 ms per attempt. Compared with the prior 495.556 ms baseline, differing workload and cache state prevent a causal speedup claim, and the backlog still grows. Remote stop, actual HOME closure, unchanged original guest, exact runtime readback and controller detachment were verified. Further investigation must distinguish individual store operations and scheduling time before attributing the remaining cost to storage.

Runtime `afc306f` adds default-off, first-32-per-cache phase timing. The diagnostic build received 25 UAM and 27 GXP records out of a maximum 64; missing UDP sequences are listed in the private evidence. Excluding each store's initial scan, received steady-record medians were UAM temporary-open 80.952 ms, close 31.203 ms, rename/replacement 215.610 ms; GXP temporary-open 196.626 ms, close 32.309 ms, rename/replacement 301.119 ms. The buffered fwrite phase was about 0.016 ms for both. Every received record had error zero and used the EEXIST replacement fallback. The combined rename phase includes the failed initial rename, unlink and retry; it does not isolate those calls. These wall times include preemption and are not isolated SD latency or FPS measurements. The capture ended with native STOP acknowledgement, actual HOME verification, exact runtime/original-guest readbacks and controller detachment. See [the opt-in observer](../tests/host/cache-store-timing.md) for phase ordering and limits.

Runtime `05b3dd0` changes only the second rename after EEXIST and successful target unlink. Its native helper translates both paths, requires matching borrowed filesystem handles, and retries the known regular file directly. Translation or native failures fall back to POSIX rename; the initial rename, deletion, quotas and desktop behavior remain unchanged. The successful direct retry avoids one repeated source-type query (five filesystem operations become four on that conditional path). Host sanitizer tests cover routing, opaque native errors, errno and fallback failures; the existing cache fixture separately covers replacement bookkeeping.

The native timing capture received 27 UAM and 27 GXP records, all DONE with error zero. Excluding initial scans, rename-phase medians were 203.756 ms UAM and 263.523 ms GXP, compared with 215.610 and 301.119 ms in the prior capture. Temporary-open medians were 63.224 and 193.507 ms. Different workloads, cache states, preemption and missing UDP records prevent a causal speedup or FPS claim. The capture did not separately count direct-helper successes versus POSIX fallbacks. Remote stop, actual HOME closure, exact runtime/original-guest readbacks and detachment were verified. The timing-disabled variant is built from the same source with identical cache keys.
