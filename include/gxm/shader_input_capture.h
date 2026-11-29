#ifndef GXM_SHADER_INPUT_CAPTURE_H
#define GXM_SHADER_INPUT_CAPTURE_H
#include "gxm/shader_identity.h"

/* Optional diagnostic wrapper: returns the original identity unchanged.
 * Capture failures never change shader creation or cache eligibility. */
char *v2h_shader_input_identity(const SceGxmProgram *,size_t,const char *,
                               const SceGxmVertexAttribute *,unsigned);
#endif
