#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static bool fail_open,fail_buffer;
static unsigned requests;
static FILE *test_fdopen(int fd,const char *mode)
{if(fail_open){errno=EMFILE;return NULL;}return fdopen(fd,mode);}
static int test_setvbuf(FILE *file,char *buffer,int mode,size_t size)
{
    assert(file && !buffer && mode==_IOFBF && size==65536);++requests;
    if(fail_buffer){errno=ENOMEM;return -1;}
    int result=setvbuf(file,buffer,mode,size);errno=ERANGE;return result;
}
#define fdopen test_fdopen
#define setvbuf test_setvbuf
#include "../../source/cache_stream.c"
#undef fdopen
#undef setvbuf
int main(void)
{
    for(unsigned failure=0;failure<2;++failure) {
        char path[]="/tmp/vita2hos-cache-stream-XXXXXX";int fd=mkstemp(path);assert(fd>=0);
        fail_buffer=failure;errno=EAGAIN;FILE *file=v2h_cache_fdopen(fd,"wb");assert(file && errno==EAGAIN);
        unsigned char data[24000],copy[sizeof(data)];memset(data,0x5a,sizeof(data));
        assert(fwrite(data,1,80,file)==80 && fwrite(data+80,1,16716,file)==16716);
        assert(fwrite(data+16796,1,sizeof(data)-16796,file)==sizeof(data)-16796 && !fclose(file));
        file=fopen(path,"rb");assert(file && fread(copy,1,sizeof(copy),file)==sizeof(copy));
        assert(!memcmp(data,copy,sizeof(copy)) && fgetc(file)==EOF && !fclose(file));
        fd=open(path,O_RDONLY);assert(fd>=0);unsigned before=requests;
        file=v2h_cache_fdopen(fd,"rb");assert(file && requests==before && !fclose(file));
        fd=open(path,O_WRONLY);assert(fd>=0);fail_open=true;errno=0;
        assert(!v2h_cache_fdopen(fd,"wb") && errno==EMFILE && requests==before);
        assert(fcntl(fd,F_GETFD)>=0);assert(!close(fd));fail_open=false;
        assert(!unlink(path));
    }
    assert(requests==2);
    puts("Cache stream: buffering request, errno, fallback usability and descriptor ownership passed (not a native I/O benchmark).");
}
