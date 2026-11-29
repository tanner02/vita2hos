#include <switch.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "config.h"
#include "cache_stream.h"
#include "cache_stream_probe.h"
#define FLAG VITA2HOS_ROOT_PATH "/cache-stream-probe.enabled"
#define REPORT VITA2HOS_ROOT_PATH "/cache-stream-probe-v1.txt"
enum { PAIRS=12, PAYLOAD=80+16716+5888 };
static unsigned char payload[PAYLOAD];
static bool report(bool fresh,const char *format,...)
{
    FILE *file=fopen(REPORT,fresh?"wb":"ab");if(!file)return false;
    va_list args;va_start(args,format);int count=vfprintf(file,format,args);va_end(args);
    bool closed=fclose(file)==0;return count>0 && closed;
}
static bool one(uint64_t epoch,unsigned pair,unsigned buffered,uint64_t *us,unsigned *buffer_size)
{
    char path[256];int length=snprintf(path,sizeof(path),VITA2HOS_ROOT_PATH "/codex-cache-io-%016" PRIx64 "-%u-%u.tmp",epoch,pair,buffered);
    if(length<0 || (unsigned)length>=sizeof(path))return false;
    uint64_t start=armGetSystemTick();
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);if(fd<0)return false;
    FILE *file=buffered?v2h_cache_fdopen(fd,"wb"):fdopen(fd,"wb");
    if(!file){close(fd);unlink(path);return false;}
    bool okay=fwrite(payload,1,80,file)==80 && fwrite(payload+80,1,16716,file)==16716 &&
        fwrite(payload+80+16716,1,5888,file)==5888;
    /* This probe is built against the actual target newlib FILE declaration.
     * It observes allocation size, not low-level write syscall counts. */
    *buffer_size=file->_bf._size>0?(unsigned)file->_bf._size:0;
    if(fclose(file))okay=false;
    *us=armTicksToNs(armGetSystemTick()-start)/1000;
    if(okay) {
        file=fopen(path,"rb");if(!file)okay=false;
        else {
            unsigned char bytes[4096];size_t offset=0;
            while(okay && offset<sizeof(payload)) {
                size_t size=sizeof(payload)-offset;if(size>sizeof(bytes))size=sizeof(bytes);
                if(fread(bytes,1,size,file)!=size || memcmp(bytes,payload+offset,size))okay=false;
                offset+=size;
            }
            if(fgetc(file)!=EOF || ferror(file))okay=false;
            if(fclose(file))okay=false;
        }
    }
    if(unlink(path))okay=false;
    return okay;
}
int cache_stream_probe(void)
{
    FILE *flag=fopen(FLAG,"rb");if(!flag)return 0;
    if(fclose(flag))return -1;
    if(!report(true,"cache-stream-probe-v1 pairs=%u bytes=%u\n",PAIRS,PAYLOAD))return -1;
    for(unsigned i=0;i<sizeof(payload);++i)payload[i]=(unsigned char)(i*131U+17U);
    uint64_t epoch=armGetSystemTick();
    for(unsigned pair=0;pair<PAIRS;++pair) {
        uint64_t elapsed[2]={0};unsigned buffers[2]={0};bool okay=true;
        /* Alternate order to balance systematic first-writer effects. */
        for(unsigned turn=0;turn<2 && okay;++turn) {
            unsigned mode=(pair+turn)&1;
            okay=one(epoch,pair,mode,&elapsed[mode],&buffers[mode]);
        }
        if(!okay || !buffers[0] || buffers[1]!=65536) {
            (void)report(false,"FAIL pair=%u baseline_buffer=%u buffered_buffer=%u\n",pair,buffers[0],buffers[1]);return -1;
        }
        if(!report(false,"PAIR %u baseline_us=%" PRIu64 " buffered_us=%" PRIu64 " baseline_buffer=%u buffered_buffer=%u readbacks=1\n",
                   pair,elapsed[0],elapsed[1],buffers[0],buffers[1]))return -1;
    }
    return report(false,"PASS complete pairs=%u readbacks=%u\n",PAIRS,PAIRS*2)?1:-1;
}
