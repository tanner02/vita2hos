#ifndef VITA2HOS_MP4_AUDIO_H
#define VITA2HOS_MP4_AUDIO_H
#include "mp4_samples.h"

typedef struct {
    uint64_t data_offset;
    uint32_t data_size, sample_rate_fixed, decoder_buffer_size, max_bitrate, average_bitrate;
    /* Container fields, not effective decoded channels/rate from ASC. */
    uint16_t channels, sample_size, es_id;
    uint8_t object_type, stream_type;
    bool upstream;
} Mp4AudioConfig;
/* ISO version-zero mp4a sample entry and nested ES/DecoderConfig descriptors.
 * The optional DecoderSpecificInfo is retained verbatim (e.g. AAC ASC), not
 * interpreted as a channel layout or a decoder support guarantee. MPEG audio
 * may have no DSI; then data_offset/data_size are zero. Unknown descriptors
 * are skipped within their parent. Limit 1 MiB / 65536 descriptors. No reads
 * escape the entry/descriptor bounds. Source stable; output atomic on error.
 * QuickTime version 1/2, wave nesting and encrypted entries are unsupported. */
Mp4SampleResult mp4_audio_config(const Mp4Reader *reader,const Mp4Box *description,Mp4AudioConfig *out);
#endif
