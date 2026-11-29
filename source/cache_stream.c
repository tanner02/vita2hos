#include <errno.h>
#include <string.h>
#include "cache_stream.h"
FILE *v2h_cache_fdopen(int fd,const char *mode)
{
    FILE *file=fdopen(fd,mode);
    if(file && !strcmp(mode,"wb")) {
        int saved_errno=errno;
        (void)setvbuf(file,NULL,_IOFBF,64U*1024U);
        errno=saved_errno;
    }
    return file;
}
