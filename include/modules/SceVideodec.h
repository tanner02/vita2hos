#ifndef VITA2HOS_SCE_VIDEODEC_H
#define VITA2HOS_SCE_VIDEODEC_H
#include <psp2/videodec.h>
/* Extensions absent from the pinned public SDK header. Flush/Available follow
 * pinned Vita3K; Stop is confirmed by the installed VitaSDK 15.2 header.
 * Neither source nor our owned probe establishes Sony hardware equivalence. */
int sceAvcdecDecodeFlush(SceAvcdecCtrl *decoder);
/* Stop is also declared with const control in the installed VitaSDK 15.2. */
int sceAvcdecDecodeStop(const SceAvcdecCtrl *decoder,SceAvcdecArrayPicture *pictures);
int sceAvcdecDecodeAvailableSize(SceAvcdecCtrl *decoder);
void SceVideodec_finish(void);
#endif
