#ifndef VITA2HOS_SCE_VIDEODEC_H
#define VITA2HOS_SCE_VIDEODEC_H
#include <psp2/videodec.h>
/* Extensions absent from the pinned public SDK header. Signatures follow the
 * pinned Vita3K SceVideodecUser provider, not a claim of Sony hardware testing. */
int sceAvcdecDecodeFlush(SceAvcdecCtrl *decoder);
int sceAvcdecDecodeStop(SceAvcdecCtrl *decoder,SceAvcdecArrayPicture *pictures);
int sceAvcdecDecodeAvailableSize(SceAvcdecCtrl *decoder);
void SceVideodec_finish(void);
#endif
