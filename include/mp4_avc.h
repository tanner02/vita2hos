#ifndef VITA2HOS_MP4_AVC_H
#define VITA2HOS_MP4_AVC_H
#include "mp4_samples.h"

typedef struct {
    uint64_t data_offset;
    uint32_t data_size;
    uint16_t width,height;
    uint8_t profile,compatibility,level,nal_length_size,sps_count,pps_count,extension_count;
    bool in_band_parameters;
} Mp4AvcConfig;
/* Validate the avcC record in an avc1/avc3 visual sample entry. Bounds-checks
 * all parameter-set arrays, without decoding SPS/PPS or promising support for
 * a particular profile. avc3 may carry parameter sets in media samples.
 * Preserves the full configuration record for the real decoder. Limit 1 MiB.
 * Requires a validated sample entry and stable reader. Output atomic on error. */
Mp4SampleResult mp4_avc_config(const Mp4Reader *reader,const Mp4Box *description,Mp4AvcConfig *out);

/* Convert one complete length-prefixed access unit to four-byte Annex B start
 * codes. No in-place conversion; input/output ranges must be disjoint. A NULL
 * output requests the size only. On invalid input/insufficient capacity both
 * output and written remain unchanged. No allocation or parameter injection. */
Mp4SampleResult mp4_avc_annexb(const void *input,size_t input_size,unsigned length_size,
                              void *output,size_t capacity,size_t *written);
/* Serialize validated avcC SPS/PPS records for the provider's first unit:
 * three-byte start code for the first parameter NAL, four for the rest.
 * Size query and failure atomicity match mp4_avc_annexb. SPS extensions with
 * payload require a separate policy and return UNSUPPORTED. No allocation. */
Mp4SampleResult mp4_avc_parameter_prefix(const void *avcc,size_t size,void *output,
                                        size_t capacity,size_t *written);
#endif
