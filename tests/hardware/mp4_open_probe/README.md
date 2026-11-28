# Owned native MP4 Open/Start/Close probe

Build under Linux/WSL with VitaSDK:

`python3 tests/hardware/mp4_open_probe/build.py --sdk /path/to/vitasdk --output /path/to/private-build`

The builder generates two guests and original structural MP4 data. It creates
local import stubs for library `8feacabd`, OpenFile `05474af0` and CloseFile
`920623c8`, plus StartFileStreaming `30e49e4d`; these are absent from the public SDK stubs. It validates both ELFs,
audits the six leak / seven normal imports against runtime exports, and records source/header and
artifact hashes. No game data or playable codec frames are included.

`normal.suprx` writes 28 PASS records to `app0:/mp4-open-probe-v2.txt`. It
checks deferred parsing, stream count and 1/10000-second duration at Start; invalid inputs; default guest file I/O; stale handles; guest file and
three-field allocator callbacks; partial reads; callback reentry; a sparse
source above 4 GiB with co64 offsets; fragment/open/close failure cleanup;
16-file capacity; and allocator pool guards. The sparse source is generated
by callbacks without allocating or uploading a 4-GiB file. Its success and
positive high-offset read count exercise both the 64-bit size return and read
offset argument. Constructor words `11111111,22222222,33333333,44444444` must
also appear with the returned handle in the opt-in persistent diagnostic log.

`leak.suprx` writes three PASS records to `app0:/mp4-open-leak-v1.txt`, retains
an open callback-backed file, and calls ExitProcess(0). The runtime must log
`PROCESS_EXIT_WITH_LIVE_MP4_HANDLES native_process_exit=1 guest_callbacks_skipped=1`
and terminate the native title. Guest close/free callbacks detect and report
unexpected invocation after the exit request. The leak guest retains its report
descriptor so those callbacks can still append a FAIL record; the native
process exit closes the descriptor. This case must not be described
as ordinary in-process cleanup: `load_process_close` must not run afterward.
Require a direct return to HOME/A Start without a software-error dialog; the
guard marker alone does not establish a clean native exit.

Both guests overwrite the owned `app0:/mp4-owned-fixture.bin`. Preserve any
previous asset, guest/module/TLS/mode/flag/report files before deployment;
observe title closure and verify every uploaded payload by readback. Enable
the existing media diagnostic flag only for these owned tests, capture fresh
reports/logs, observe HOME/A Start afterward, detach input, and restore originals.
Normal MP4 module availability is not enabled by this probe.

`verify.py REPORT [--leak]` checks report contents only. Native success also
requires matching runtime/guest identities, fresh report creation, the correct
exit/guard log, observed title closure and restoration evidence. These cases do
not prove playback, packet/stream-info APIs, private option effects or Sony equivalence.

`tests/host/mp4_open_probe.c` runs the same source with the real provider and
Linux I/O/mapping substitutes. Generate the fixture header with `fixture.generate`
and include its directory when compiling; build once normally and once with
`-DLEAK_TEST`. Each binary takes a private output directory. The leak model
checks the guard, then closes the handle solely for sanitizer cleanup. That
model cleanup is not a native execution or termination claim.
