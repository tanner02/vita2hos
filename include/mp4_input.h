#ifndef VITA2HOS_MP4_INPUT_H
#define VITA2HOS_MP4_INPUT_H
#include <psp2/avplayer.h>
#include "mp4_box.h"

/* Thread-confined owner, initialized to zero. Uses the public AvPlayer callback
 * ABI, also constructed by the observed SDK MP4 caller. No guest handle ABI or
 * private MP4 error codes are implied by this internal adapter. */
typedef struct {
    SceAvPlayerFileReplacement callbacks;
    Mp4Reader reader;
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
/* Invalidates the reader even if close reports failure. Exactly one close per
 * successful open; recursive operations from callbacks return BUSY/false. */
Mp4InputResult mp4_input_close(Mp4Input *input);
#endif
