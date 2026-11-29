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
