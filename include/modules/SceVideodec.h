#ifndef VITA2HOS_SCE_VIDEODEC_H
#define VITA2HOS_SCE_VIDEODEC_H
#include <psp2/videodec.h>
/* Legacy transport recovered from the firmware user/kernel wrappers: the
 * first three words are opaque, followed by workspace pointer and byte size.
 * Initialization preserves the descriptor and uses the supplied workspace. */
typedef struct {
    uint32_t reserved[3];
    void *pBuf;
    uint32_t size;
} SceVideodecMemoryInfo;
int sceVideodecQueryMemSize(SceVideodecType codec,const SceVideodecQueryInitInfo *query,uint32_t *size);
int sceVideodecInitLibraryWithUnmapMem(SceVideodecType codec,SceVideodecMemoryInfo *memory,const SceVideodecQueryInitInfo *query);
/* Extensions absent from the pinned public SDK header. Flush/Available follow
 * pinned Vita3K; Stop is confirmed by the installed VitaSDK 15.2 header.
 * Neither source nor our owned probe establishes Sony hardware equivalence. */
int sceAvcdecDecodeFlush(SceAvcdecCtrl *decoder);
/* Stop is also declared with const control in the installed VitaSDK 15.2. */
int sceAvcdecDecodeStop(const SceAvcdecCtrl *decoder,SceAvcdecArrayPicture *pictures);
int sceAvcdecDecodeAvailableSize(SceAvcdecCtrl *decoder);
void SceVideodec_finish(void);
#endif
