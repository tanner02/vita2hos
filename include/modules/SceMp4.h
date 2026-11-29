#ifndef VITA2HOS_SCE_MP4_H
#define VITA2HOS_SCE_MP4_H
#include "mp4_session.h"
/* Seven words confirmed by the SDK caller. Workspace/worker policies in words
 * 3..6 are retained but not fully implemented. Module availability is independent
 * of diagnostic logging; unsupported inputs fail in the shared exports. */
uint32_t sceMp4OpenFile(const char *path,const SceAvPlayerFileReplacement *file,
    const Mp4Allocator *allocator,uint32_t configuration3,uint32_t configuration4,
    uint32_t configuration5,uint32_t configuration6);
int sceMp4CloseFile(uint32_t handle);
/* Parses metadata/sample tables after Open; duration uses 1/10000-second ticks.
 * This is container preparation, not codec playback or module availability. */
int sceMp4StartFileStreaming(uint32_t handle,uint32_t *stream_count,uint64_t *duration);
/* Compact (d5b26179) and named (8be0e3d3) layouts are distinct. Both retain
 * caller bytes outside populated fields; capacities are 320 and 344 bytes. */
int sceMp4_D5B26179(uint32_t handle,int32_t index,void *info);
int sceMp4GetStreamInfo(uint32_t handle,int32_t index,void *info);
/* Stream enable consumes its low byte. Reset restarts enabled streams only.
 * Unit is the fixed 52-byte guest record; its 32-bit data/capacity prefix may
 * supply writable storage. HLE-allocated unit storage expires at Close. */
int sceMp4EnableStream(uint32_t handle,int32_t index,uint32_t enable);
int sceMp4Reset(uint32_t handle);
int sceMp4GetNextUnit(uint32_t handle,void *unit);
/* Reference variants select the last enabled video, reposition companion
 * tracks and return the listed keyframe without consuming its cursor. */
int sceMp4GetNextUnit2Ref(uint32_t handle,void *unit);
int sceMp4GetNextUnit3Ref(uint32_t handle,void *unit);
/* Private unsigned timestamp occupies R2/R3 after the handle on ARM32.
 * Success repositions streams and refreshes the selected converter prefix. */
int sceMp4JumpPTS(uint32_t handle,uint64_t pts);
/* Observed reader controls, not playback/cursor controls. The first two are
 * void and require prepared streams; stop also works before Start. */
void sceMp4_CB91CEBC(uint32_t handle); /* allow read-ahead; does not restart stop */
void sceMp4_D2871F1C(uint32_t handle); /* drain/bypass read-ahead */
int sceMp4_C05DFF01(uint32_t handle);  /* stop new read-ahead fills */
int sceMp4GetNextUnitData(uint32_t handle,void *destination);
/* Observed provider operation: clear the first 12 record bytes. The handle
 * is ignored, including after CloseFile; no allocation is freed here. */
void sceMp4ReleaseBuffer(uint32_t handle,void *unit);
/* Raw unsigned two-register behavior verified against the inspected provider;
 * the named conversions are asymmetric. Do not infer an inverse relationship. */
uint64_t sceMp4PTSToTime(uint64_t value);
uint64_t sceMp4TimeToPTS(uint64_t value);
/* Nonzero requires native process exit: host teardown cannot run guest callbacks. */
int SceMp4_finish(void);
#endif
