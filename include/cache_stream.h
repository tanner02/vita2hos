#ifndef V2H_CACHE_STREAM_H
#define V2H_CACHE_STREAM_H
#include <stdio.h>
/* stdio owns the requested buffer and releases it on fclose. A buffering
 * allocation failure preserves the original usable stream and errno. */
FILE *v2h_cache_fdopen(int fd,const char *mode);
#endif
