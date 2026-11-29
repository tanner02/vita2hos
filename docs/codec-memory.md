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

Sysmem preserves natural block alignment from the least-significant set bit of
the requested size, as in the pinned Vita3K provider, together with the memory
type minimum and any explicit alignment. In particular, a three MiB allocation
starts on a MiB boundary. Main physically contiguous memory uses a MiB minimum.
This lets codec pools satisfy their callers' aligned suballocations within the
declared pool capacity; allocation never extends past that capacity.

Internal decoder leases pin individual allocations. Free and close reject an
allocation or pool with a live lease; failed shutdown retains all pools. Decoder
shutdown must release those leases before codec-engine shutdown, followed by
Sysmem and device destruction. Unexpected live leases cause native process exit
instead of destroying a device with outstanding mappings. Internal lease values
are move-only and must not be copied.

The local firmware wrappers and exported implementation were inspected statically
to establish parameter transport and allocation rules. UID validation and resource
limits are implemented by this runtime; this is not a claim of complete Sony
kernel error equivalence.

The legacy video query and initialization calls now use typed arguments: a
32-byte configuration union, a four-byte query result, and a 20-byte memory
descriptor on the guest ABI. Its first three words remain opaque and unchanged;
the final words supply the workspace pointer and capacity. The queried size is
the software decoder's actual aligned YUV conversion workspace, not a guessed
hardware-driver allocation. Conversion writes into this workspace. A null
pointer with zero capacity requests runtime-owned workspace instead.

The library supports one to four independent decoder handles. Conversion is
serialized, so the library shares one maximum-frame workspace; decode, flush,
and stop state remain separate for each handle. Caller-provided workspace and
frame buffers retain codec allocations or Sysmem backing where available.
Ordinary mapped buffers remain subject to the caller's lifetime contract.
Library termination rejects live decoders; deleting all decoders and terminating
the library releases pins before pool free and close.

Legacy configuration validates the recovered bounds (64 through 1920 by 64
through 1088, at most four streams, reference count constrained by a 12 MiB
picture budget). These checks do not establish complete firmware equivalence
or successful playback of a particular game. Owned host tests cover four
interleaved contexts, exact output comparison, guarded workspace, and retiring
the guest backing UID during decoding. The owned MP4 probe's `--legacy-memory`
variant additionally builds the same path for native testing; a build or host
report alone does not establish hardware execution.
