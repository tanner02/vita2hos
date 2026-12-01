# ARM32 fixed executable layouts

The native runtime and directly executed Vita code share one ARM32 process.
ET_SCE_EXEC segments retain their linked addresses. The loader reserves all
segments before mapping writable or executable aliases. An unmapped address
inside the kernel's heap or alias reservation cannot hold a CodeMemory mapping.

The early preflight reads the ELF/SELF header, at most 64 program headers, and
SELF segment descriptors. It checks validated, page-rounded fixed ranges against
the current kernel heap and alias reservations before reading and hashing the
whole executable. Malformed, unsupported, encrypted or unreadable metadata falls
through to the existing loader. ZIP/VPK and relocatable images also fall through.
The complete loader remains responsible for validating and mapping every image
on a compatible layout; preflight does not establish that a file can execute.

A domain-separated metadata tag identifies retry layouts. It is not a content
hash and does not replace the full source tag used by thread-pointer plans.
Changing the layout metadata changes the retry identity. Changed payload bytes
are always read and hashed when the full loader runs. File mutation between the
two checks may invalidate the hint; the full loader still validates its own bytes.
There is no persistent hint file or per-game address table. Reports include
metadata bytes read and file length, with the existing 64-restart limit intact.

## Kernel constraints

The console used for development reports firmware 16.1.0 and Atmosphere 1.8.0.
The corresponding published source is tagged `1.8.0-prerelease`; these observations
describe that source rather than establishing the identity of a running kernel
binary.

Its ARM32 small map occupies the first GiB, with the null guard excluded; the
large map occupies the remaining three GiB. Heap and alias reservations are one
GiB each, leaving one GiB distributed by randomized offsets in two-MiB units.
With ASLR disabled, alias is placed at `0x40000000..0x80000000` and heap at
`0x80000000..0xc0000000`. Fixed guest addresses in the latter range still conflict.
Removing the alias reservation assigns that capacity to the heap; it does not
free an equivalent gap. Selecting a 64-bit address space for an ARM32 process is
rejected by the kernel. Disabling ASLR is controlled by loader launch flags,
rather than an ordinary NPDM field.

These constraints rule out treating an NPDM bit change as a universal fix. Early
preflight reduces work during retries; it does not make placements deterministic
or guarantee compatibility for every fixed executable. A deterministic solution
needs a compatible process-layout mechanism or execution/address translation.

Primary sources:

- [Kernel region placement](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libmesosphere/source/kern_k_page_table_base.cpp)
- [Region sizes and address limits](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libvapours/include/vapours/svc/svc_memory_map.hpp)
- [Process flag validation](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/libraries/libmesosphere/source/svc/kern_svc_process.cpp)
- [Loader launch flags](https://github.com/Atmosphere-NX/Atmosphere/blob/1.8.0-prerelease/stratosphere/loader/source/ldr_process_creation.cpp)


## Observed retry failure and conflict diagnostics

An original-game trial on runtime `8a1aaa2` reached the reservation-error
screen before any guest shader or display marker. Its 64-restart budget did
not produce a usable launch. Best-effort UDP captured 59 restart lines with
largest received attempt 63, and 63 positive preflight messages; those counts
are received records, not an exact launch count. Remote stop was acknowledged
from the final process and closed HOME was observed afterward. The original
guest and corrected runtime remained installed. This trial yields no game
visual or FPS result, and does not invalidate the separate owned gamma test.

The boolean preflight record alone does not identify which reserved region or
fixed segment collided, or show whether successive process layouts differ.
The optional conflict-detail API preserves the old metadata check and tag,
returns the first overlapping program-header index, rounded guest interval,
region index and interval, and clears its output when no conflict is returned.
No reservation or loader validation is removed. Native records log the queried
alias/heap intervals and first conflict once per validated preflight, with
preflight duration and a monotonic timestamp. They are bounded by the existing
restart budget and contain no game-specific address constants. Observing these
records is required before attributing the retry delay to a particular region
or claiming that relaunch changes its placement.
