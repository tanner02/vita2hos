#ifndef AUDIO_OUT_CONVERT_H
#define AUDIO_OUT_CONVERT_H

#include <stdint.h>
#include <stddef.h>

/* Pure guest→device conversion helpers for sceAudioOutOutput. Host-testable
 * (no switch.h dependencies). Guest format per port config: S16PCM mono or
 * stereo at the port sample rate; device format: stereo S16 48kHz. */

#define AUDIO_OUT_MAX_VOL 32767

/* Convert `frames` guest frames into `out_frames` stereo device frames.
 * - mono source duplicates into both channels; stereo interleaves L/R
 * - src_rate→dst_rate linear resampling (nearest source sample)
 * - volumes are 0..32767 per channel, applied after mixing
 * Saturating clamp guards volume-scaled peaks. out_frames may differ from
 * frames when resampling; src_step/src_pos drive the source walk. */
static inline void audio_out_convert_stereo(const int16_t *src, unsigned src_frames,
                                            int mono, uint32_t src_rate, uint32_t dst_rate,
                                            unsigned out_frames, int vol_l, int vol_r,
                                            int16_t *dst)
{
    if (!src_frames) src_frames = 1;
    if (!dst_rate) dst_rate = src_rate;
    for (unsigned i = 0; i < out_frames; ++i) {
        /* Nearest-source-sample walk; src_step/src_pos in 16.16 fixed point
         * keeps 44100→48000 and 48000→48000 (identity) simple and fast. */
        uint32_t pos = (uint32_t)(((uint64_t)i * src_rate) / dst_rate);
        if (pos >= src_frames) pos = src_frames - 1;
        int32_t l, r;
        if (mono) {
            l = r = src[pos];
        } else {
            l = src[pos * 2];
            r = src[pos * 2 + 1];
        }
        l = (l * vol_l) / AUDIO_OUT_MAX_VOL;
        r = (r * vol_r) / AUDIO_OUT_MAX_VOL;
        if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
        dst[i * 2] = (int16_t)l;
        dst[i * 2 + 1] = (int16_t)r;
    }
}

#endif
