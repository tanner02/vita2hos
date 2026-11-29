# AAC backend

The isolated AAC bridge supports mono and stereo AAC-LC, raw access units and
ADTS, using the same pinned FFmpeg 8.0.1 source as AVC. HE-AAC/SBR configuration
returns unsupported until its configuration and output-rate behavior have owned
fixture coverage. Adding the backend does not by itself enable the Vita audio
exports; their shared lifecycle and external-context integration are separate.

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
establish Vita API compatibility or Switch playback.

`tools/build-avc-ffmpeg.sh` now enables both AAC and H264 decoders and parsers.
CMake adds the AAC bridge only when the supplied prepared build contains AAC;
older H264-only builds remain usable. Prepared libraries stay outside the SDK.
