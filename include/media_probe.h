#ifndef VITA2HOS_MEDIA_PROBE_H
#define VITA2HOS_MEDIA_PROBE_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Explicit diagnostic run: module presence is not decoder implementation. */
bool media_probe_active(void);
void media_probe_record(const char *format, ...) __attribute__((format(printf,1,2)));
void media_probe_finish(void);
/* Native-thread-local diagnostic focus. Finish invalidates every thread's
 * focus; claims are bounded and never acquire the report/file lock. */
void media_probe_focus_current_thread(void);
bool media_probe_claim_kernel_event(void);
/* Separate first-four sleep budget on metadata-focused native threads. */
bool media_probe_claim_delay_event(void);
/* Optional native observer. Invoked once per focused thread/epoch, unlocked. */
void media_probe_set_focus_callback(void (*callback)(void));
#ifdef __cplusplus
}
#endif
#endif
