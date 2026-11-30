#pragma once
#include <stdbool.h>

/* Opt-in native control, independent of guest threads and input. The callback
 * must terminate the native title without guest teardown or logging locks. */
int host_control_start(void (*terminate)(void));
bool host_control_enabled(void);
/* A failed join retains the native resources; the caller must end the title. */
int host_control_finish(void);
