# AAC backend

The isolated AAC bridge supports mono and stereo AAC-LC, raw access units and
ADTS, using the same pinned FFmpeg 8.0.1 source as AVC. HE-AAC/SBR configuration
returns unsupported until its configuration and output-rate behavior have owned
fixture coverage. Builds with AAC enabled expose the shared Vita Audiodec query,
create, decode, reset and deletion paths for both ordinary and external contexts.

Normal AT9 and AAC libraries have independent initialization and resource budgets
(at most 16 AT9 channels or eight AAC streams). External contexts use independent
process records and can be created before ordinary InitLibrary. Terminating an
ordinary library leaves external decoders usable. AAC info accepts the 16-byte
prefix or the 20-byte form; omitted SBR configuration defaults to zero.

GetContextSize validates configuration without allocating or changing caller
memory. The current AAC workspace is 5,888 bytes, aligned to 256 bytes; this is
the software provider's actual requirement, not Sony firmware's workspace size.
External workspaces retain real CodecEngine or Sysmem ownership until deletion.
Freeing the original guest allocation handle cannot unmap a live decoder's
workspace. FFmpeg metadata remains private. Unowned mapped workspaces retain the
caller's lifetime responsibility.

The bridge uses fixed-width public fields and compiles with full-width enums.
FFmpeg pointers remain private. Input is copied into an owned, padded packet;
PCM is converted to interleaved signed 16-bit samples in caller-supplied scratch.
The caller publishes PCM and consumption counters only after a successful call.
Raw AAC configuration uses an AudioSpecificConfig derived from channel count
and the indexed sample rate. Frame output must match that configuration and fit
the admitted capacity.

The pinned private codec callback reports consumed input bytes. The public
send/receive API cannot report that value for raw units inside a larger admitted
span. This private dependency stays inside the bridge and requires the reviewed
8.0.1 source. Decoding shares the FFmpeg lock with AVC. Reset constructs a fresh
context before replacing the old one; an allocation failure retains the current
context. A plain AAC flush retains stream history and does not reproduce fresh
decoding.

`tests/host/verify-aac-decoder.py` generates original sine-wave samples with the
local FFmpeg encoder and verifies all eight combinations of mono/stereo,
44.1/48 kHz and raw/ADTS. It compares real PCM to FFmpeg output with a maximum
tolerance of two signed 16-bit sample values. Tests also check exact consumption
with admitted trailing data, protected input-page boundaries, output canaries,
two interleaved contexts, independent reset, invalid configuration, capacity
failures and malformed data. These host tests and a native ARM32 compile do not
establish Switch playback. `tests/host/verify-audiodec-aac.py` additionally checks
the typed Vita provider, stream budgets, normal/external library independence,
workspace leases, protected pointers and unchanged AT9 decoding. The owned
`tests/hardware/audiodec_aac_probe` guest exercises those shared exports on ARM32;
its report verifier requires 429 passing checks across all eight configurations.
Native execution, fresh reports and process exit must be verified separately.

`tools/build-avc-ffmpeg.sh` now enables both AAC and H264 decoders and parsers.
CMake adds the AAC bridge only when the supplied prepared build contains AAC;
older H264-only builds remain usable. Prepared libraries stay outside the SDK.
