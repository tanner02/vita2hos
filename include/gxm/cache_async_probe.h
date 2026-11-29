#ifndef GXM_CACHE_ASYNC_PROBE_H
#define GXM_CACHE_ASYNC_PROBE_H
/* 0 absent, 1 passed, -1 failed, -2 live writer requires native process exit. */
int gxp_cache_async_probe(void);
int uam_cache_async_probe(void);
#endif
