# Mutex handle compatibility investigation

Regular mutex Open/Close use separate process handles for a shared mutex.
`sceKernelCreateMutex` accepts `SCE_KERNEL_ATTR_OPENABLE`; Open searches
openable mutex names and returns a fresh handle. Close releases an opened
handle and Delete releases a creator handle. Closing the final handle applies
the existing deletion/wakeup path; other handles keep ownership and wait queues
alive. In addition to host/ARM regressions, runtime `c2b48e4` passed the owned
Switch probe's 49 legacy-SDK and 53 modern-SDK checks. Both runs read back their
explicit process SDK word, exited with native result 0 and returned to HOME.
This verifies the HLE on Switch; it is not execution on a Vita.

Static inspection of the installed firmware establishes these paths:

| SceThreadmgr export | NID | Thumb entry |
| --- | --- | --- |
| `sceKernelOpenMutex` | `0x52E17182` | `0x8102d671` |
| `sceKernelCloseMutex` | `0x03E23AF6` | `0x8102d705` |
| `sceKernelDeleteMutex` | `0xCB78710D` | `0x8102d6f9` |
| `_sceKernelCreateMutex` | `0x92667AE5` | `0x8102a8c5` |

Close and Delete enter the same helper at `0x8102c350`, with mode 0 and 1
respectively. It validates the process UID's class, obtains its attributes,
conditionally checks a version-like value, and calls `kscePUIDClose`.
The class/attribute failure path returns the mutex-ID error. The helper tests
attribute bit `0x80000`, inverted for Close. A mismatched mode can pass only
when the additional query succeeds and its output is at most `0x030fffff`.

Open validates/copies a name into a 32-byte buffer, looks up the global UID,
checks its class, and opens a process UID with attribute `0x80000`.
The corresponding Sysmem allocation path creates a separate process UID
entry; repeated opens must not simply return the creator's UID. Creation
instead calls `kscePUIDOpenByGUIDWithFlags` with flag 1, which marks the base
UID for automatic lifetime management. Process-handle closure removes its
base-UID reference; the shared object must not be destroyed while other
opened handles still retain it. Object storage, waiting operations and
condition references also require their own lifetime accounting.

The name-copy helper rejects a name that does not terminate within 32 bytes
when OPENABLE is set. Creation passes that flag to the same helper; ordinary
non-openable creation permits truncation. The allowed creation attributes
include OPENABLE; the current HLE rejects it before reaching that behavior.

The extra version query is import NID `0xCAE820B2`, library
`SceSysrootForDriver` (`0x2ED7F97A`). Its Sysmem export at `0x8102131d`
forwards to a registered handler table. The actual registration and producer
were traced: Sysmem setter `0xD29BCA77` installs the table at sysroot `+0x360`;
Processmgr's table `0x8100a3d0` has callback `0x81000a69` at `+0x40`.
That callback copies process-object `+0x148`. Processmgr passes the address of
that field as the fifth argument to Modulemgr export `0xA85A44D7`; its actual
load path validates PSP2 parameters and copies their `+0x0c` word to the output.
Thus this is the process's compiled SDK/firmware word on the inspected path.
The official function name remains unknown. Process-parameter structure version
at offset `+0x08`, its SDK/firmware field at `+0x0c`, and module SDK metadata
are distinct values.

The loader now preserves the SDK word separately, and Processmgr publishes an
atomic snapshot for mutex compatibility. SDKs before `0x03100000` permit the
opposite Close/Delete handle role, matching the observed firmware branch.
Newer SDKs reject that mismatch without consuming the handle. Missing SDK
metadata remains zero; that fallback has not been checked on a Vita.

Evidence identity:

- Extracted Threadmgr ELF SHA-256:
  `595e821b6c99c894620b4ff352f3b8309e23da96ce00d0a34dcc05ec7892f6d5`.
- Extracted Sysmem ELF SHA-256:
  `9d923d62f7b75d837191b2eb22784e9485ec18c81f95214f9f3d8a5954f8e98d`.
- Ghidra/REA used regular ARM ELF views preserving exact PT_LOAD bytes,
  addresses, flags and BSS sizes; actual export/import pointers supplied
  function entries and instruction state. Relocations were not applied.
  This is static evidence, not execution on a Vita.

Private full evidence, manifests and provider results are retained under
`work/mutex-provider-rea` in the development workspace. No firmware bytes or
decompiled bodies belong in the repository.

ARM UBSan and host ASan/UBSan checks cover ownership, contention, ordering,
timeouts, deletion, condition reacquisition and logging races. Additional
checks cover distinct opened UIDs, failed-open cleanup, handle-role rejection
and the SDK threshold, closing the creator with another handle alive, final
close during a wait, condition wakeup across handle closure, and isolation
from lightweight APIs. Loader/process tests distinguish the SDK word from
structure version and check snapshot teardown. These are HLE regression
tests, not native Vita conformance. Cross-class name lookup, duplicate-name
policy and complete condition-reference lifetime conformance remain to verify.
The game's missing CloseMutex
call was observed during the loading transition, but has not been shown
to cause the loading stall.
