#include <switch.h>
/* Compiled with the runtime's normal enum ABI, with no FFmpeg headers. */
static Mutex avc_guard;
void v2h_avc_backend_lock(void) { mutexLock(&avc_guard); }
void v2h_avc_backend_unlock(void) { mutexUnlock(&avc_guard); }
