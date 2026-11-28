#ifndef VITA2HOS_SCE_MP4_H
#define VITA2HOS_SCE_MP4_H
#include "mp4_session.h"
/* Seven words confirmed by the SDK caller. Words 3..6 are retained; their
 * private provider semantics remain unverified. Normal module load remains
 * unavailable until streaming is complete. */
uint32_t sceMp4OpenFile(const char *path,const SceAvPlayerFileReplacement *file,
    const Mp4Allocator *allocator,uint32_t configuration3,uint32_t configuration4,
    uint32_t configuration5,uint32_t configuration6);
int sceMp4CloseFile(uint32_t handle);
/* Nonzero requires native process exit: host teardown cannot run guest callbacks. */
int SceMp4_finish(void);
#endif
