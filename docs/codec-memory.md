# Codec memory ownership

The codec-engine provider manages caller-owned memory through the four UID-based
unmap-memory exports. Open takes a base and size and returns a real pool UID;
there is no third output argument. Allocation takes UID, byte count and alignment;
free takes UID and the returned address. Close takes the UID.

The pool uses host-side allocation metadata and does not write allocator headers
into the caller's memory. The base and size must be multiples of 256 bytes.
Allocations round up to 256 bytes. Alignments below 256 normalize to 256; larger
alignments must be powers of two no greater than one MiB. Alignment applies to
the actual address, including a base that is not itself MiB-aligned. Overflow,
exhaustion and invalid allocation requests return no pointer. The provider caps
simultaneously open pools at 256 and rejects overlapping pools.

Open retains a Sysmem span and checks its mapping permissions. Removing the
guest memory UID immediately hides that UID while internal leases keep its CPU
memory and GPU mapping alive. The final lease releases that storage. Permission
queries alone are snapshots and do not provide this ownership guarantee.

Internal decoder leases pin individual allocations. Free and close reject an
allocation or pool with a live lease; failed shutdown retains all pools. Decoder
shutdown must release those leases before codec-engine shutdown, followed by
Sysmem and device destruction. Unexpected live leases cause native process exit
instead of destroying a device with outstanding mappings. Internal lease values
are move-only and must not be copied.

The local firmware wrappers and exported implementation were inspected statically
to establish parameter transport and allocation rules. UID validation and resource
limits are implemented by this runtime; this is not a claim of complete Sony
kernel error equivalence. Decoder query/init integration is a separate provider
step; an exported symbol by itself does not establish working playback.
