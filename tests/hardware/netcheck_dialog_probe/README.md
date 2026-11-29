# Owned NetCheckDialog public API probe

This fixture calls the public Vita API through pinned vita-headers declarations.
It is intended for the vita2hos adapter policy: status polling completes unavailable
PSN with SIGN_OUT and unsupported adhoc with NOT_SUPPORTED. It does not establish
native Vita UI timing or authentication behavior. Building never installs or executes it.

The successful report contains exactly 32 ordered PASS rows after its header.
It checks initial NONE; idle result/abort/term NOT_IN_USE; NULL initialization;
invalid mode; SDK-initialized PSN parameters; active NULL result; NOT_FINISHED
result/term before status; busy initialization; explicit abort; FINISHED status;
two complete 132-byte aborted snapshots with result=2, psnModeSucceeded=0 and
124 reserved zero bytes; termination/reset; PSN reinitialization and SIGN_OUT;
finished abort preserving failure; unsupported adhoc completion; final NONE and
repeated termination. Every result call uses 16-byte guards and every error checks
the entire 132-byte destination plus guards unchanged. Cleanup aborts/terminates
an active dialog on early failure. Success calls sceKernelExitProcess(0).

The parameter initializer is the actual pinned SDK inline implementation.
Its sceClibMemset dependency is defined locally as a byte loop, avoiding a libc
runtime dependency. `-fno-strict-aliasing` accommodates the pinned SDK inline
magic-number pointer cast without changing its header. Compile-time assertions
check parameter size224/mode offset80/result size132 and guard offsets.
The fixture does not assert modern process-SDK magic rejection: its process image
has no explicitly verified process parameter SDK word. Host tests cover that rule.

Build under WSL Ubuntu-26.04 as root from the checkout:

```sh
python3 tests/hardware/netcheck_dialog_probe/build.py \
  --sdk /work/vitasdk-hardware/vitasdk \
  --output /work/codex-netcheck-dialog-probe
python3 tests/hardware/netcheck_dialog_probe/verify-report.py --selftest
```

The builder emits ELF, SUPRX, creation log and manifest. It checks the exact
nine imported library/NID/symbol triples against runtime EXPORT declarations,
rejects unexpected/missing imports and calls tools/guest_elf.py validate_guest.
The manifest records source, guest and pinned header SHA256, including the
`guest_sha256` field required by hardware packaging.

For a later explicitly authorized hardware run, preserve existing payloads,
establish closure, remove/replace any old `app0:/netcheck-dialog-probe-v1.txt`,
verify staged bytes by readback, launch, fetch the fresh report and run:

```sh
python3 tests/hardware/netcheck_dialog_probe/verify-report.py /path/to/netcheck-dialog-probe-v1.txt
```

Require independent native process exit status0 and observed title closure.
Report contents establish neither execution freshness nor native exit status.
The verifier requires exact ASCII bytes, header, row order, values, count and
trailing newline; FAIL, extra rows and malformed rows are rejected. Its selftest
uses one synthetic good report and eleven corrupt variants. Synthetic tests
do not constitute hardware execution.

A separate Switch run on runtime `7cc7a55` passed all 32 ordered checks and
returned native exit status0; see `docs/netcheck-dialog.md`. Vita execution
and full interactive backend conformance remain unverified.
