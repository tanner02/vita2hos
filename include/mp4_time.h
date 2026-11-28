#ifndef VITA2HOS_MP4_TIME_H
#define VITA2HOS_MP4_TIME_H
#include "mp4_movie.h"

typedef enum {MP4_TIME_FLOOR,MP4_TIME_CEIL} Mp4TimeRounding;
/* Exact checked conversion without floating point or compiler 128-bit types.
 * Scales must be nonzero. Failure leaves out unchanged, including overflow. */
bool mp4_time_rescale_u64(uint64_t value,uint32_t from,uint32_t to,Mp4TimeRounding rounding,uint64_t *out);
bool mp4_time_rescale(int64_t value,uint32_t from,uint32_t to,Mp4TimeRounding rounding,int64_t *out);

#define MP4_MAX_EDITS 64
typedef struct {uint64_t movie_start,duration;int64_t media_start;bool dwell;} Mp4Edit;
typedef struct {
    uint32_t movie_scale,media_scale,count;
    uint64_t duration;
    bool edited,duration_unknown;
    Mp4Edit edits[MP4_MAX_EDITS];
} Mp4Timeline;
typedef struct {int64_t media_time;uint32_t edit;bool dwell;uint64_t remaining_movie;} Mp4TimelinePoint;
typedef enum {MP4_TIME_OK,MP4_TIME_EMPTY,MP4_TIME_END,MP4_TIME_INVALID,
    MP4_TIME_IO_ERROR,MP4_TIME_UNSUPPORTED,MP4_TIME_LIMIT,MP4_TIME_RANGE} Mp4TimeResult;
/* Validated stable track source; v0/v1 elst, at most 64 entries / 65536 boxes.
 * Rate 1 and rate 0 (ISO dwell) are supported. Other rates are explicit errors.
 * Empty/repeated/zero-duration edits are preserved; no edit list is identity.
 * This is ISO timing, not the private Sony PTS/Time convention. Output atomic. */
Mp4TimeResult mp4_timeline_open(const Mp4Reader *reader,const Mp4Track *track,
                              uint32_t movie_scale,Mp4Timeline *out);
/* Select the half-open edit containing a movie tick, rounding media position
 * down. EMPTY/END/errors leave output unchanged. Dwell returns its fixed media
 * time and remaining_movie describes the held presentation interval. */
Mp4TimeResult mp4_timeline_media_at(const Mp4Timeline *timeline,uint64_t movie_time,Mp4TimelinePoint *out);
/* Map a media PTS using an explicit edit (zero for identity). Deliberately
 * unclipped to retain signed decode preroll. Repeated edits are unambiguous.
 * Dwell has no inverse and returns UNSUPPORTED; an empty edit returns EMPTY. */
Mp4TimeResult mp4_timeline_timestamp(const Mp4Timeline *timeline,uint32_t edit,int64_t media_pts,
                                   Mp4TimeRounding rounding,int64_t *movie_pts);
#endif
