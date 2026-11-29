#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#define TEST_THREADED_MUTEX
#define VITA2HOS_PROBE_HOST
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "guest_memory_host.c"
#include "../../source/mp4_box.c"
#include "../../source/mp4_movie.c"
#include "../../source/mp4_samples.c"
#include "../../source/mp4_input.c"
#include "../../source/mp4_avc.c"
#include "../../source/mp4_audio.c"
#include "../../source/mp4_time.c"
#include "../../source/mp4_session.c"
#include "../../source/modules/SceMp4.c"
static const char *probe_root;
static int exit_status=-999;
bool media_probe_active(void){return false;}
void media_probe_focus_current_thread(void){}
void media_probe_record(const char *format,...){(void)format;}
SceUID sceIoOpen(const char *path,int flags,SceMode mode)
{
    assert(!strncmp(path,"app0:/",6));char full[1024];
    int n=snprintf(full,sizeof(full),"%s/%s",probe_root,path+6);assert(n>0 && (unsigned)n<sizeof(full));
    int access=flags&3,native=access==SCE_O_RDWR?O_RDWR:access==SCE_O_WRONLY?O_WRONLY:O_RDONLY;
    if(flags&SCE_O_CREAT)native|=O_CREAT;
    if(flags&SCE_O_TRUNC)native|=O_TRUNC;
    if(flags&SCE_O_APPEND)native|=O_APPEND;
    return open(full,native,mode);
}
int sceIoClose(SceUID fd){return close(fd);}
SceSSize sceIoWrite(SceUID fd,const void *data,SceSize size){return (SceSSize)write(fd,data,size);}
int sceIoPread(SceUID fd,void *data,SceSize size,SceOff offset){return (int)pread(fd,data,size,(off_t)offset);}
int sceIoGetstatByFd(SceUID fd,SceIoStat *out)
{
    struct stat info;if(fstat(fd,&info))return -1;memset(out,0,sizeof(*out));out->st_size=info.st_size;return 0;
}
int sceKernelExitProcess(int status){exit_status=status;return 0;}
#include "../hardware/mp4_open_probe/main.c"
int main(int argc,char **argv)
{
    assert(argc==2);probe_root=argv[1];assert(!mkdir(probe_root,0700) || errno==EEXIST);
    int result=module_start(0,NULL);assert(!result && !exit_status);
#ifdef LEAK_TEST
    assert(SceMp4_finish()<0 && exit_expected && pool_live && !source.closes && !frees);
    /* Source-model cleanup only. The native title must exit without these
     * callbacks; actual process termination is verified separately on Switch. */
    assert(report_fd>=0 && !sceIoClose(report_fd));report_fd=-1;
    exit_expected=false;unsigned count=0;
    for(unsigned i=0;i<MP4_FILES;++i)if(files[i].state==LIVE){++count;assert(!sceMp4CloseFile(files[i].handle));}
    assert(count==1 && !SceMp4_finish());
    puts("Owned MP4 leak-exit source model: PASS (not native process execution)");
#else
    assert(!SceMp4_finish());puts("Owned MP4 Open/Close source model: PASS");
#endif
    return 0;
}
