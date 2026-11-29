#ifndef GXM_SHADER_IDENTITY_H
#define GXM_SHADER_IDENTITY_H
#include <stddef.h>
#include "gxm/program.h"

/* Optional cache identity for a self-contained GXP in an independently known
 * readable allocation. Copies every declared program byte and every hint field;
 * guest addresses and padding outside the GXP are not identities. NULL means
 * fall back to normal translation. Success returns free()-owned text. */
char *gxm_shader_identity(const SceGxmProgram *program, size_t available,
    const char *name, const SceGxmVertexAttribute *attributes, unsigned count);
extern const char gxm_translation_cache_revision[];
#endif
