#ifndef V2H_NATIVE_FPSCR_H
#define V2H_NATIVE_FPSCR_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#ifdef __SWITCH__
/* Observe the calling native thread without changing control or status bits. */
uint32_t v2h_native_fpscr(void);
#else
static inline uint32_t v2h_native_fpscr(void) { return 0; }
#endif
#ifdef __cplusplus
}
#endif
#endif
