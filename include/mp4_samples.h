#ifndef VITA2HOS_MP4_SAMPLES_H
#define VITA2HOS_MP4_SAMPLES_H
#include "mp4_movie.h"

typedef struct { uint64_t offset; uint32_t count, stride; uint8_t version; } Mp4Table;
typedef struct { uint64_t begin,end; } Mp4MediaRange;
typedef struct {
    Mp4Reader reader;
    Mp4Box descriptions;
    Mp4Table sizes,chunks,mapping,timing,composition,sync;
    uint32_t sample_count,constant_size,description_count,media_count;
    uint8_t compact_bits;
    bool has_sync;
    Mp4MediaRange media[64];
} Mp4Samples;
typedef struct {
    uint32_t index,chunk,chunk_left,chunk_samples,description,mapping_index;
    uint32_t timing_index,timing_left,delta,composition_index,composition_left;
    uint32_t sync_index,next_sync;
    uint64_t next_change,offset,dts;
    int64_t composition_offset;
} Mp4SampleCursor;
typedef struct {
    uint64_t offset,dts;
    int64_t pts; /* media ticks, before track edits */
    uint32_t size,duration,description_index;
    bool sync;
} Mp4Sample;
typedef struct {uint64_t dts;int64_t pts;uint32_t duration;} Mp4SampleTime;
typedef struct {
    uint32_t index,timing_index,timing_left,delta,composition_index,composition_left;
    uint64_t dts;int64_t composition_offset;
} Mp4TimeCursor;
typedef enum {
    MP4_SAMPLE_OK,MP4_SAMPLE_END,MP4_SAMPLE_INVALID,MP4_SAMPLE_IO_ERROR,
    MP4_SAMPLE_UNSUPPORTED,MP4_SAMPLE_LIMIT
} Mp4SampleResult;

/* Requires a validated, unmodified track from mp4_movie_read and a stable
 * source. Nonfragmented self-contained tracks only; at most 64 media ranges,
 * 64 data references and 2^22 samples/table entries. No payload buffering.
 * Fragmented tables require a separate fragment iterator. Outputs unchanged
 * on errors. Table values and totals are validated at open; individual sample
 * extents are checked against mdat payloads by next, before exposing them. */
Mp4SampleResult mp4_samples_open(const Mp4Reader *r,const Mp4Track *track,Mp4Samples *out);
/* Guest provider policy: validate sample tables without rediscovering mdat or
 * trailing top-level boxes. Sample arithmetic and payload reads remain bounded
 * by the advertised reader extent, with I/O failure propagated at read time. */
Mp4SampleResult mp4_samples_open_provider(const Mp4Reader *r,const Mp4Track *track,Mp4Samples *out);
/* Return an indexed sample-entry box; codec-specific children/payloads are
 * interpreted by codec providers. Index is one-based, output atomic on error. */
Mp4SampleResult mp4_sample_description(const Mp4Samples *samples,uint32_t index,Mp4Box *out);
/* Start/reset with an all-zero cursor; subsequently pass the unmodified cursor
 * and samples returned by these APIs. Cursor/output unchanged on END/error.
 * Description indices are one-based. Caller must resolve codec configs and
 * apply edits before decoding/scheduling; no codec support is implied. */
Mp4SampleResult mp4_sample_next(const Mp4Samples *samples,Mp4SampleCursor *cursor,Mp4Sample *out);
typedef enum {
    MP4_SYNC_AT_OR_BEFORE,MP4_SYNC_BEFORE,MP4_SYNC_AT_OR_AFTER,MP4_SYNC_AFTER
} Mp4SyncDirection;
/* Zero-based indexed preview, before consumption. No payload reads or walk
 * through earlier samples. The next call with the returned cursor returns this
 * same sample. END at or beyond sample_count; outputs unchanged. */
Mp4SampleResult mp4_sample_seek_index(const Mp4Samples *samples,uint32_t index,
                                     Mp4SampleCursor *cursor,Mp4Sample *preview);
/* Decode-interval index only, without payload or media-extent access. Exact
 * end of decode duration returns sample_count; later times return END.
 * This is raw DTS, not PTS, edit-list or private time-conversion policy. */
Mp4SampleResult mp4_sample_index_dts(const Mp4Samples *samples,uint64_t target,uint32_t *out);
/* Indexed raw timing only. Does not read size/chunk/sync tables or payload,
 * validate a media extent, or consume a cursor. Output unchanged on failure. */
Mp4SampleResult mp4_sample_time(const Mp4Samples *samples,uint32_t index,Mp4SampleTime *out);
/* All-zero cursor starts a sequential metadata-only timing walk. Read only
 * timing/composition runs as needed, not one file read per sample. Caller
 * retains the unmodified cursor. Cursor/output unchanged on END/error. */
Mp4SampleResult mp4_sample_time_next(const Mp4Samples *samples,Mp4TimeCursor *cursor,Mp4SampleTime *out);
/* Binary search for a sync sample relative to a zero-based index (the EOF
 * index sample_count is allowed). Absent stss means every sample is sync;
 * an explicitly empty table means none. BEFORE/AFTER are strict; AT_OR modes
 * include equality. No qualifying sample returns END with output unchanged. This
 * primitive does not define private reference-read fallback/enable policies. */
Mp4SampleResult mp4_sample_find_sync(const Mp4Samples *samples,uint32_t index,
                                    Mp4SyncDirection direction,uint32_t *out);
/* Position BEFORE the sample whose decode interval contains media_dts; return
 * a preview without consuming it. Optionally move to the preceding sync sample.
 * END means beyond decode duration or no preceding sync sample. This is DTS,
 * not a PTS/edit-list/roll-recovery/private JumpPTS policy. Held data unaffected.
 * Scans table runs, binary-searches sync entries and batches size summation
 * within one chunk. No media payload reads or full sample-cursor walk.
 * Cursor/preview unchanged on every failure, including END. */
Mp4SampleResult mp4_sample_seek_dts(const Mp4Samples *samples,uint64_t media_dts,bool preceding_sync,
                                   Mp4SampleCursor *cursor,Mp4Sample *preview);
#endif
