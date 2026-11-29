#ifndef THREAD_PROBE_H
#define THREAD_PROBE_H
#include "native_thread_context.h"
typedef int (*ThreadProbeSample)(uint32_t uid,NativeThreadSample *out);
/* Launch-owned singleton: start/finish serialized, focus may race finish.
 * Both media-probe.enabled and thread-probe.enabled must be present. */
int thread_probe_start(ThreadProbeSample sample,void (*fatal_exit)(void));
void thread_probe_focus(uint32_t uid);
/* Bounded join; failure retains native resources for whole-process exit. */
int thread_probe_finish(void);
#endif
