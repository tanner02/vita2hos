# Network-check dialog

NetCheck now uses a separate locked lifecycle instead of the original immediate
success stub. The public exports use the 224-byte parameter and 132-byte result
ABI, with explicitly 32-bit guest pointer fields. VitaSDK ARM compilation checks
the parameter field offsets and result size against the pinned public headers.

Initialization validates the mapped parameter, mode, common-parameter magic and
relevant optional payload ranges. Magic validation uses the loaded executable's
compiled SDK version: SDK 2.00 and later require the embedded parameter's address
plus `0xc0d1a109`; older executables do not require magic. The parameter's own SDK
field does not select this rule. Initialization retains no guest pointers.

A successful Init enters RUNNING. Status and CommonDialogUpdate pump the host
backend to completion. GetResult during RUNNING and Term before completion
return NOT_FINISHED. Calls without an active instance return NOT_IN_USE;
initializing an active instance returns BUSY. Term releases the finished instance.
An explicit Abort while running publishes a stable ABORTED result, with false
PSN success and zero reserved bytes. GetResult then copies all 132 bytes.
Abort after completion preserves the completed outcome. Failed calls preserve
the destination. Invalid mappings receive INVALID_ARGUMENT rather than being
dereferenced.

The current backend has **no PSN authentication, PS3 connection or adhoc UI**.
Modes 2 and 3 complete with SIGN_OUT; other valid modes complete with
NOT_SUPPORTED. GetResult returns the backend error and leaves its output
unchanged. This is an explicit host adapter policy, not a claim that Vita's
interactive UI has the same completion timing or error presentation. No network
connection or authentication success is synthesized. The first eight result
calls are logged with their return codes and callers for bounded diagnosis.

Static firmware inspection establishes the Init parameter sizes and validation
branches, the compiled-SDK magic rule, GetResult's finished/error/copy paths,
and Term's finished-state requirement. CommonDialog initialization stores the
return from LibKernel library `0xcae9ace6`, NID `0x9f793f84`. That export reads
a snapshot populated from the executable process parameter at offset `0x0c`,
after checking the PSP2 parameter magic and nonzero structure version. This
confirms that the magic rule uses the process compiled SDK, independently of
the dialog parameter's SDK field. Evidence is retained privately under
`work/netcheck-provider-rea/CommonDialog/{lifecycle-results,validation-results}`.
The analysis views use the original section addresses and Thumb entry hints;
no firmware code is distributed here. Ghidra sometimes merges code beyond a
stack-check failure call, so conclusions use the normal path and corresponding
bounded Thumb disassembly.

Host ASan/UBSan and ARM UBSan checks cover lifecycle transitions, busy/concurrent
Init, legacy/modern SDK rules, mode validation, guard pages, read-only input,
unmapped input after Init, complete guarded output and unchanged error buffers.
The owned public-API Switch probe passed all 32 ordered checks on runtime
`7cc7a55`, including complete guarded abort snapshots and unchanged signed-out
and unsupported error buffers. Its fresh report SHA256 was
`c1b09412cbd01fd2d25f38605470b3851386f6a52fbb37e74188e7c39161d4af`.
The native process returned zero and HOME showed A Start. The fixture uses
public SDK imports; see `tests/hardware/netcheck_dialog_probe`.

Other common-dialog families still contain bring-up stubs. Rendering,
configuration validation, Vita caller-thread rules, nested dialog categories,
interactive connection flows and authenticated PSN remain unfinished. This
change alone does not establish a fix for the game's loading stall.
