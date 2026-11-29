#ifndef VITA2HOS_MP4_INPUT_H
#define VITA2HOS_MP4_INPUT_H
#include <psp2/avplayer.h>
#include "mp4_box.h"
typedef struct Mp4ReadControl Mp4ReadControl;
/* Controls are thread-safe; the owner must keep this object alive until all
 * controlled inputs have closed and all control callers have returned. */
Mp4ReadControl *mp4_read_control_create(void);
void mp4_read_control_destroy(Mp4ReadControl *control);
void mp4_read_control_pause(Mp4ReadControl *control);
void mp4_read_control_resume(Mp4ReadControl *control);
void mp4_read_control_stop(Mp4ReadControl *control);

/* Thread-confined owner, initialized to zero. Uses the public AvPlayer callback
 * ABI, also constructed by the observed SDK MP4 caller. No guest handle ABI or
 * private MP4 error codes are implied by this internal adapter. */
typedef struct {
    unsigned char *data;
    uint64_t begin;
    uint32_t size;
} Mp4ReadWindow;
#define MP4_READ_WINDOWS 4
typedef struct {
    SceAvPlayerFileReplacement callbacks;
    Mp4Reader reader;
    Mp4ReadControl *control;
    Mp4ReadWindow windows[MP4_READ_WINDOWS]; /* Most recently used first. */
    uint32_t cache_epoch;
    bool direct_source;
    bool opened,in_callback;
} Mp4Input;
typedef enum { MP4_INPUT_OK, MP4_INPUT_INVALID, MP4_INPUT_BUSY,
               MP4_INPUT_OPEN_ERROR, MP4_INPUT_CLOSE_ERROR } Mp4InputResult;

/* Requires all four callbacks. Copies their table, calls open then size, and
 * retains the open source until close. File contents/size must remain stable.
 * The reader is valid only until close; do not copy/move its owning Mp4Input.
 * Callback reads may be short; zero/negative/overreported reads fail. A failed
 * exact read can have partially modified its destination. No payload buffering. */
Mp4InputResult mp4_input_open(Mp4Input *input,const char *path,
                              const SceAvPlayerFileReplacement *callbacks);
/* Optional owner-thread read-ahead, up to four lazy 64-KiB LRU windows. Small
 * metadata/payload reads can reuse different windows without thrashing. Reads
 * of 64 KiB or more and HTTP(S) callback sources use direct I/O. Pause drains
 * the logical cache and bypasses read-ahead. Stop prevents future fills but
 * retains ready bytes; resume does not restart a stopped reader. Stop during
 * a fill is observed when a callback returns. No callback runs off-thread. */
Mp4InputResult mp4_input_open_controlled(Mp4Input *input,const char *path,
    const SceAvPlayerFileReplacement *callbacks,Mp4ReadControl *control);
/* Invalidates the reader even if close reports failure. Exactly one close per
 * successful open; recursive operations from callbacks return BUSY/false. */
Mp4InputResult mp4_input_close(Mp4Input *input);
#endif
