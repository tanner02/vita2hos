# Owned mutex process-handle probe

This freestanding Vita guest uses public mutex, process-parameter and file APIs. It creates an OPENABLE mutex, obtains distinct alias UIDs, verifies shared ownership through cross-alias operations, releases the creator and aliases independently, and checks final name disappearance/stale UIDs. It also checks private and invalid/too-long names. Separate objects exercise Close on a creator and Delete on an opened handle across the SDK compatibility boundary. It does not test duplicate-name policy, threads, open-count limits or condition references.

```sh
python3 tests/hardware/mutex_handle_probe/build.py --sdk /path/to/vitasdk --output /private/mutex-probe
python3 tests/hardware/mutex_handle_probe/verify-report.py /private/mutex-handle-probe-legacy-v1.txt --variant legacy
python3 tests/hardware/mutex_handle_probe/verify-report.py /private/mutex-handle-probe-modern-v1.txt --variant modern
```

The builder emits `legacy.suprx` and `modern.suprx`. It resolves the actual system variable export **NID 0x70FBA1E7**, validates its file-backed PSP2 process-parameter header, and patches only the owned final guest's word at `+0x0c` to **0x030fffff** or **0x03100000**. It records the pointer, ELF file offset, structure size/version, original/replacement bytes, actual changed offsets and readback in `manifest.json`. The full binary comparison permits changes only within that four-byte word; fewer bytes can differ because equal byte positions remain unchanged. The separate DF084DFA libcparam and module SDK metadata remain untouched. Structure version at `+0x08` is never used as the compiled SDK.

Both guests share the same code. At runtime `sceKernelGetProcessParam()` reads back the actual SDK word, selects its report filename and prints its variant, PSP2 magic and SDK value. An unexpected SDK writes an invalid-variant report and fails. This avoids relying on the toolchain's default SDK value or a compile-time label. Legacy role mismatches must succeed; modern mismatches must return exactly `0x80028141` and retain the original handle.

Successful reports are `app0:/mutex-handle-probe-legacy-v1.txt` (49 PASS rows) and `app0:/mutex-handle-probe-modern-v1.txt` (53 PASS rows). The verifier requires exact header/variant, PASS order, values and fresh distinct alias UIDs. Each report row is appended and the file closed before continuing. Failed runs attempt cleanup and request exit status 1; complete runs release every handle and request exit status 0. Lock uses timeout zero; other acquisitions use TryLock, so there is no unbounded mutex wait.

The builder audits all 12 emitted `(library NID, function NID, symbol)` imports against repository exports and runs `validate_guest` on the original and each patched guest. It never installs or executes a guest. Builder validation proves artifact metadata only. Independently establish removal/replacement of old reports and native exit status 0 when running the fixture; report contents alone establish neither.
