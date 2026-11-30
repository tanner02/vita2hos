#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>
#include "config.h"
#include "log.h"
#include "gxm/shader_input_capture.h"
#include "vita_sha1.h"

#ifndef GXM_INPUT_CAPTURE_FLAG
#define GXM_INPUT_CAPTURE_FLAG VITA2HOS_ROOT_PATH "/shader-input-capture.enabled"
#endif
#ifndef GXM_INPUT_CAPTURE_DIRECTORY
#define GXM_INPUT_CAPTURE_DIRECTORY VITA2HOS_ROOT_PATH "/shader-input-capture"
#endif
#ifndef GXM_INPUT_CAPTURE_FILES
#define GXM_INPUT_CAPTURE_FILES 256U
#endif
#ifndef GXM_INPUT_CAPTURE_BYTES
#define GXM_INPUT_CAPTURE_BYTES (32U*1024U*1024U)
#endif
static Mutex capture_lock;
static atomic_uint configured; /* 0 unchecked, 1 disabled, 2 enabled. */
static unsigned captures;
static size_t bytes;
static uint64_t epoch;

static bool enabled(void)
{
    unsigned state=atomic_load_explicit(&configured,memory_order_acquire);
    if(state)return state==2;
    mutexLock(&capture_lock);
    state=atomic_load_explicit(&configured,memory_order_relaxed);
    if(!state) {
        FILE *flag=fopen(GXM_INPUT_CAPTURE_FLAG,"rb");
        state=flag && !fclose(flag)?2:1;
        if(state==2)epoch=armGetSystemTick();
        atomic_store_explicit(&configured,state,memory_order_release);
    }
    mutexUnlock(&capture_lock);return state==2;
}
bool v2h_shader_input_capture_active(void) { return enabled(); }

void v2h_shader_text_capture(const char *identity,const char *source,uint32_t stage,
                             const uint32_t fpscr[4],bool success)
{
    if(!identity || !source || !fpscr || stage>5 || !enabled())return;
    const size_t limit=2U*1024U*1024U;
    size_t length=strnlen(source,limit+1),identity_size=strnlen(identity,limit+1);
    if(!length || length>limit || !identity_size || identity_size>limit)return;
    size_t cost=88U+length;
    mutexLock(&capture_lock);
    if(captures>=GXM_INPUT_CAPTURE_FILES || cost>GXM_INPUT_CAPTURE_BYTES-bytes) {
        mutexUnlock(&capture_lock);return;
    }
    unsigned index=captures++;bytes+=cost;
    unsigned char header[88]={0};memcpy(header,"V2GXT001",8);
    for(unsigned i=0;i<8;++i)header[8+i]=(unsigned char)(epoch>>(i*8));
    uint32_t fields[]={index,stage,(uint32_t)length,fpscr[0],fpscr[1],fpscr[2],fpscr[3],success?1U:0U};
    for(unsigned i=0;i<8;++i)for(unsigned j=0;j<4;++j)header[16+i*4+j]=(unsigned char)(fields[i]>>(j*8));
    VitaSha1 hash;vita_sha1_init(&hash);vita_sha1_update(&hash,identity,identity_size);vita_sha1_finish(&hash,header+48);
    vita_sha1_init(&hash);vita_sha1_update(&hash,source,length);vita_sha1_finish(&hash,header+68);
    char path[768];int n=snprintf(path,sizeof(path),"%s/%016" PRIx64 "-%04u.glslcap",GXM_INPUT_CAPTURE_DIRECTORY,epoch,index);
    bool okay=false;
    if(n>0 && (size_t)n<sizeof(path) && (!mkdir(GXM_INPUT_CAPTURE_DIRECTORY,0700) || errno==EEXIST)) {
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
        if(fd>=0) {
            FILE *file=fdopen(fd,"wb");
            if(file) {
                okay=fwrite(header,1,sizeof(header),file)==sizeof(header) && fwrite(source,1,length,file)==length;
                if(fclose(file))okay=false;
            } else close(fd);
        }
    }
    mutexUnlock(&capture_lock);
    LOG("GXM_SHADER_TEXT_CAPTURE epoch=%016" PRIx64 " index=%u stage=%u source_bytes=%zu fpscr=%08" PRIx32 " saved=%u",
        epoch,index,stage,length,fpscr[2],(unsigned)okay);
}
char *v2h_shader_input_identity(const SceGxmProgram *program,size_t available,
    const char *name,const SceGxmVertexAttribute *attributes,unsigned count)
{
    char *identity=gxm_shader_identity(program,available,name,attributes,count);
    if(!identity || !enabled())return identity;
    size_t length=strlen(identity);
    mutexLock(&capture_lock);
    if(captures>=GXM_INPUT_CAPTURE_FILES || length>GXM_INPUT_CAPTURE_BYTES-bytes) {
        mutexUnlock(&capture_lock);return identity;
    }
    unsigned index=captures++;bytes+=length;
    /* Quotas count attempts, including failed/partial writes. O_EXCL prevents
     * a nonce collision from overwriting a previous capture or user file. */
    char path[768];
    int n=snprintf(path,sizeof(path),"%s/%016" PRIx64 "-%04u.identity",GXM_INPUT_CAPTURE_DIRECTORY,epoch,index);
    bool okay=false;
    if(n>0 && (size_t)n<sizeof(path) &&
       (!mkdir(GXM_INPUT_CAPTURE_DIRECTORY,0700) || errno==EEXIST)) {
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
        if(fd>=0) {
            FILE *file=fdopen(fd,"wb");
            if(file) {
                okay=fwrite(identity,1,length,file)==length;
                if(fclose(file))okay=false;
            } else close(fd);
        }
    }
    mutexUnlock(&capture_lock);
    LOG("GXM_SHADER_INPUT_CAPTURE epoch=%016" PRIx64 " index=%u program=%p identity_bytes=%zu saved=%u",
        epoch,index,(const void *)program,length,(unsigned)okay);
    return identity;
}
