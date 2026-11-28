#ifndef VITA2HOS_MP4_SESSION_H
#define VITA2HOS_MP4_SESSION_H
#include "mp4_input.h"
#include "mp4_samples.h"

/* The observed MP4 allocator contains these three public AvPlayer fields,
 * not the two additional texture callbacks. Its cookie must outlive leases. */
typedef struct {
    void *object;
    SceAvPlayerAlloc allocate;
    SceAvPlayerFree deallocate;
} Mp4Allocator;
typedef struct Mp4Session Mp4Session;
typedef struct Mp4Packet Mp4Packet;
typedef enum { MP4_SESSION_OK,MP4_SESSION_END,MP4_SESSION_INVALID,
    MP4_SESSION_IO_ERROR,MP4_SESSION_UNSUPPORTED,MP4_SESSION_LIMIT,
    MP4_SESSION_MEMORY,MP4_SESSION_BUSY } Mp4SessionResult;
typedef struct { Mp4Sample sample; const void *data; uint32_t track; } Mp4PacketView;

/* Internal container API, not guest export/error/layout declarations. One
 * owner thread reads/resets/closes; packet release may run on other threads.
 * Custom allocators must permit those frees. NULL allocator uses malloc/free.
 * All sources must stay stable. On failure, output pointers remain unchanged. */
Mp4SessionResult mp4_session_open(const char *path,const SceAvPlayerFileReplacement *file,
                                 const Mp4Allocator *allocator,Mp4Session **out);
const Mp4Movie *mp4_session_movie(const Mp4Session *session); /* borrowed until close */
/* One raw indexed sample of the selected track. No Annex B conversion,
 * edit-list application, timestamp rescaling or codec support is implied.
 * At most 64 held packets / 16 MiB payload per session. Cursor unchanged on
 * failure/END; ownership of a returned packet must be moved, never copied. */
Mp4SessionResult mp4_session_read(Mp4Session *session,uint32_t track,Mp4Packet **out);
Mp4SessionResult mp4_session_reset(Mp4Session *session,uint32_t track);
bool mp4_packet_view(const Mp4Packet *packet,Mp4PacketView *out);
void mp4_packet_release(Mp4Packet **packet); /* consumes one unique owner, NULL is harmless */
/* Closes I/O once and consumes the session even if close fails. Outstanding
 * packet data remains valid until release; the allocator is retained for it. */
Mp4SessionResult mp4_session_close(Mp4Session **session);
#endif
