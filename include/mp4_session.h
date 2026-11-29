#ifndef VITA2HOS_MP4_SESSION_H
#define VITA2HOS_MP4_SESSION_H
#include "mp4_input.h"
#include "mp4_samples.h"
#include "mp4_avc.h"
#include "mp4_audio.h"
#include "mp4_time.h"

/* The observed MP4 allocator contains these three public AvPlayer fields,
 * not the two additional texture callbacks. Its cookie must outlive leases. */
typedef struct {
    void *object;
    SceAvPlayerAlloc allocate;
    SceAvPlayerFree deallocate;
} Mp4Allocator;
typedef struct Mp4Session Mp4Session;
typedef struct Mp4Packet Mp4Packet;
typedef struct Mp4CodecConfig Mp4CodecConfig;
typedef enum { MP4_SESSION_OK,MP4_SESSION_END,MP4_SESSION_INVALID,
    MP4_SESSION_IO_ERROR,MP4_SESSION_UNSUPPORTED,MP4_SESSION_LIMIT,
    MP4_SESSION_MEMORY,MP4_SESSION_BUSY } Mp4SessionResult;
typedef struct { Mp4Sample sample; const void *data; uint32_t track; } Mp4PacketView;
typedef enum {MP4_CODEC_AVC,MP4_CODEC_MPEG4_AUDIO} Mp4CodecKind;
typedef struct {
    Mp4CodecKind kind;
    uint32_t track,description_index,sample_entry,size;
    const void *data;
    /* data_offset in metadata is the original file position. data above is
     * the independent retained copy of avcC / DecoderSpecificInfo bytes. */
    union {Mp4AvcConfig avc;Mp4AudioConfig audio;} metadata;
} Mp4CodecView;

/* Internal container API, not guest export/error/layout declarations. One
 * owner thread reads/resets/closes; packet/config release may run on other threads.
 * Custom allocators must permit those frees. NULL allocator uses malloc/free.
 * All sources must stay stable. On failure, output pointers remain unchanged. */
/* Connect opens and sizes the source without reading container bytes. Prepare
 * validates metadata/sample tables later. Before preparation, movie returns
 * NULL and track operations fail. Failed prepare keeps I/O open for close or
 * an explicit retry; success is cached, including after samples are consumed.
 * Both calls obey the same owner-thread/reentrant BUSY rule as read/close. */
Mp4SessionResult mp4_session_connect(const char *path,const SceAvPlayerFileReplacement *file,
                                    const Mp4Allocator *allocator,Mp4Session **out);
/* Optional owner-thread byte cache and externally owned reader controls.
 * Control lifetime must cover the connected session and concurrent controls. */
Mp4SessionResult mp4_session_connect_controlled(const char *path,const SceAvPlayerFileReplacement *file,
    const Mp4Allocator *allocator,Mp4ReadControl *control,Mp4Session **out);
Mp4SessionResult mp4_session_prepare(Mp4Session *session);
/* Guest-provider selection: omit tracks without tkhd enabled bit, compact in
 * source order, reject an empty selection. A successfully prepared session
 * cannot switch between this policy and the all-track prepare API. */
Mp4SessionResult mp4_session_prepare_enabled(Mp4Session *session);
/* Convenience transaction: connect+prepare, closing on preparation failure. */
Mp4SessionResult mp4_session_open(const char *path,const SceAvPlayerFileReplacement *file,
                                 const Mp4Allocator *allocator,Mp4Session **out);
bool mp4_session_sample_count(const Mp4Session *session,uint32_t track,uint32_t *out);
bool mp4_session_sample_index(const Mp4Session *session,uint32_t track,uint32_t *out);
bool mp4_session_has_sync_table(const Mp4Session *session,uint32_t track,bool *out);
bool mp4_session_timing_runs(const Mp4Session *session,uint32_t track,uint32_t *out);
const Mp4Movie *mp4_session_movie(const Mp4Session *session); /* borrowed until close */
/* One raw indexed sample of the selected track. No Annex B conversion,
 * edit-list application, timestamp rescaling or codec support is implied.
 * At most 64 held packets/configs / 16 MiB payload per session. Cursor unchanged on
 * failure/END; ownership of a returned packet must be moved, never copied. */
/* Preview next raw sample without payload reads/cursor advancement. Successful
 * previews cache their table work through retries, until read/reset/seek. */
Mp4SessionResult mp4_session_peek(Mp4Session *session,uint32_t track,Mp4Sample *out);
Mp4SessionResult mp4_session_read(Mp4Session *session,uint32_t track,Mp4Packet **out);
/* Read an indexed packet lease without changing any cursor or preview cache.
 * Same allocation/lifetime limits and callback BUSY rule as consuming read. */
Mp4SessionResult mp4_session_read_index(Mp4Session *session,uint32_t track,uint32_t index,Mp4Packet **out);
Mp4SessionResult mp4_session_index_dts(Mp4Session *session,uint32_t track,uint64_t target,uint32_t *out);
Mp4SessionResult mp4_session_sample_time(Mp4Session *session,uint32_t track,uint32_t index,Mp4SampleTime *out);
Mp4SessionResult mp4_session_time_next(Mp4Session *session,uint32_t track,Mp4TimeCursor *cursor,Mp4SampleTime *out);
Mp4SessionResult mp4_session_reset(Mp4Session *session,uint32_t track);
Mp4SessionResult mp4_session_find_sync(Mp4Session *session,uint32_t track,uint32_t index,
                                      Mp4SyncDirection direction,uint32_t *out);
/* Atomically reposition selected tracks to zero-based sample indices. Each
 * selected index may equal sample_count (EOF), never exceed it. Validate all
 * selected samples/table entries and media extents before changing any cursor
 * or preview cache. The next read returns the indexed sample (or END); no
 * payload reads. Indices are copied before callbacks. Unselected tracks and
 * outstanding packet/config owners remain unchanged. A zero mask is a no-op.
 * This defines no private reference, timing, enabled-stream or seek policy. */
Mp4SessionResult mp4_session_reposition(Mp4Session *session,uint32_t track_mask,
                                       const uint32_t indices[MP4_MAX_TRACKS]);
/* Copy the track's ISO edit map. Does not consume samples or enable playback;
 * private Sony time units remain unverified. Output unchanged on failure. */
Mp4SessionResult mp4_session_timeline(Mp4Session *session,uint32_t track,Mp4Timeline *out);
/* Explicit media DTS seek; next read returns the previewed sample. Only the
 * selected track cursor changes, atomically on success. Existing packet/config
 * owners remain valid. This does not define the private guest JumpPTS ABI. */
Mp4SessionResult mp4_session_seek_dts(Mp4Session *session,uint32_t track,uint64_t media_dts,
                                     bool preceding_sync,Mp4Sample *preview);
/* One-based description index, independent of sample cursors. Retains an
 * immutable config copy with the same allocator/after-close lifetime as a
 * packet. Configs and packets share the 64-object / 16-MiB payload budget.
 * No ASC interpretation, codec-support promise or guest ABI layout implied. */
Mp4SessionResult mp4_session_codec_config(Mp4Session *session,uint32_t track,
                                         uint32_t description_index,Mp4CodecConfig **out);
bool mp4_codec_config_view(const Mp4CodecConfig *config,Mp4CodecView *out);
void mp4_codec_config_release(Mp4CodecConfig **config);
bool mp4_packet_view(const Mp4Packet *packet,Mp4PacketView *out);
void mp4_packet_release(Mp4Packet **packet); /* consumes one unique owner, NULL is harmless */
/* Closes I/O once and consumes the session even if close fails. Outstanding
 * packet/config data remains valid until release; the allocator is retained for it. */
Mp4SessionResult mp4_session_close(Mp4Session **session);
#endif
