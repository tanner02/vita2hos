#ifndef GXM_SHADER_MATH_PROBE_H
#define GXM_SHADER_MATH_PROBE_H
#ifdef __cplusplus
extern "C" {
#endif
/* Startup only: 0 absent, 1 passed, -1 failed with GPU idle, -2 requires
 * immediate native process exit with all GPU resources still mapped. */
int gxm_shader_math_probe(void);
#ifdef __cplusplus
}
#endif
#endif
