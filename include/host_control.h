#pragma once

/* Opt-in native control, independent of guest threads and input. The callback
 * must terminate the native title without guest teardown or logging locks. */
int host_control_start(void (*terminate)(void));
/* A failed join retains the native resources; the caller must end the title. */
int host_control_finish(void);
