# Bounded native thread-context observer

Both `/vita2hos/media-probe.enabled` and `/vita2hos/thread-probe.enabled` must be
present. No observer worker is created otherwise. The observer starts only after
the guest images load and the thread manager initializes. The first native thread
focused by a successful MP4 metadata query becomes its target. After 1.5 seconds,
three samples are attempted at half-second intervals. No title addresses are
embedded, and no instructions or guest stack memory are read.

The thread registry read lock retains the target UID record and native handle
through pause, context capture and resume. A failed pause does not trigger a
resume. A failed capture still triggers resume after a successful pause. The
observer releases the registry lock and resumes the target before report or file
operations. A failed resume or damaged output guard invokes whole-process native
exit directly, without acquiring report locks. A pre-existing thread suspension
is rejected by the kernel's pause operation and is not undone by the observer.

The observer is stopped and joined before thread-manager quiescence or resource
teardown. A half-second join failure retains its resources and exits the native
process. Kernel SVC completion itself still requires kernel progress; this is a
diagnostic observer, not a guarantee against every kernel/driver stall. Authenticated
remote termination remains independent of the observer and thread registry.

`lookup=0` means the native UID record was found and sampling was attempted;
`lookup=-1` means no started, noncompleted record was available. The report includes
the pause/read/resume results, guards and copied PC/SP/LR/FP/PSTATE. Addresses are
observations, not an unwound stack. Sampling perturbs scheduling. A native syscall
or bridge PC does not by itself prove a fault in that primitive.

## Context ABI

The installed libnx32 header defines a 0x198-byte context. The Atmosphere ARMv8
kernel source uses a 0x320-byte context, including the 32-bit caller entry point.
Passing the SDK structure as a stack buffer would be unsafe for that output ABI.
The observer uses an explicit fixed-width, 16-byte-aligned 0x320-byte structure
with compile-time size/offset checks and surrounding canaries. It reads ARM32
SP/LR/FP from the appropriate saved general registers using the known process
ISA (`isa32=1`), rather than a mode bit in the kernel-sanitized PSTATE. The running kernel's
behavior must still be checked against an owned, known-PC fixture before using
this observer to diagnose a game.

The SDK also declares but does not link the context SVC stub. A small ARM wrapper
passes the output pointer and handle in r0/r1 to SVC 0x33 and returns its result.
The observer checks syscall capability hints before creating its worker.

`tests/hardware/mp4_decode_probe/build.py --thread-sampling` builds that fixture.
It emits `thread-probe-fixture-v1.txt` with its relocated spin-function address;
the build manifest records the audited function size. Its ordinary v2 report
remains 123 checks and 18 decoded frames. The unmodified metadata fixture checks
early-exit cancellation, and an absent thread-probe flag checks the default path.

Primary sources:

- [32-bit and 64-bit context SVC paths](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libmesosphere/source/svc/kern_svc_thread.cpp)
- [Kernel context structure](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libvapours/include/vapours/svc/svc_types_common.hpp)
- [Pause state validation and context capture](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libmesosphere/source/kern_k_thread.cpp)
- [Process ISA selection and PSTATE masking](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libmesosphere/source/arch/arm64/kern_k_thread_context.cpp)
