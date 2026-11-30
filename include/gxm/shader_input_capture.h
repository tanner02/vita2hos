#ifndef GXM_SHADER_INPUT_CAPTURE_H
#define GXM_SHADER_INPUT_CAPTURE_H
#include <stdbool.h>
#include "gxm/shader_identity.h"

/* Optional diagnostic wrapper: returns the original identity unchanged.
 * Capture failures never change shader creation or cache eligibility. */
char *v2h_shader_input_identity(const SceGxmProgram *,size_t,const char *,
                               const SceGxmVertexAttribute *,unsigned);
bool v2h_shader_input_capture_active(void);
/* FP observations: conversion entry/exit, native compiler call entry/exit.
 * The source is copied before its caller frees it; capture failure is optional. */
void v2h_shader_text_capture(const char *,const char *,uint32_t,const uint32_t[4],bool);
#endif
