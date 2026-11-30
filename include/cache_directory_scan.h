#ifndef VITA2HOS_CACHE_DIRECTORY_SCAN_H
#define VITA2HOS_CACHE_DIRECTORY_SCAN_H

#if defined(__SWITCH__) || defined(V2H_NATIVE_SCAN_TEST)
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#ifdef V2H_NATIVE_SCAN_TEST
#include "cache_directory_switch.h"
#else
#include <switch.h>
#endif

#define UAM_CACHE_DIRECTORY_BATCH 16U
_Static_assert(sizeof(FsDirectoryEntry)*UAM_CACHE_DIRECTORY_BATCH<=16U*1024U,
    "native cache scan batch exceeds 16 KiB");

typedef bool (*UamCacheNativeEntryFn)(void *context,const char *name,
    int32_t type,int64_t size);
typedef void (*UamCacheNativeReadFn)(void *context);
typedef void (*UamCacheNativeCloseFn)(void *context);

/* Return false with an errno-compatible error; fsdev retains ownership of fs. */
static bool uam_cache_directory_scan_native(const char *directory,
    UamCacheNativeEntryFn on_entry,UamCacheNativeReadFn before_read,
    UamCacheNativeCloseFn before_close,void *context,uint32_t *error)
{
    FsFileSystem *fs=NULL;char fs_path[FS_MAX_PATH];
    if(error)*error=0;
    errno=0;
    if(fsdevTranslatePath(directory,&fs,fs_path)) {
        if(error)*error=(uint32_t)(errno?errno:EIO);
        return false;
    }
    if(!fs) {if(error)*error=EIO;return false;}
    FsDir dir;
    Result result=fsFsOpenDirectory(fs,fs_path,
        FsDirOpenMode_ReadFiles|FsDirOpenMode_ReadDirs,&dir);
    if(result) {if(error)*error=EIO;return false;}

    FsDirectoryEntry entries[UAM_CACHE_DIRECTORY_BATCH];
    bool okay=true;
    for(;;) {
        if(before_read)before_read(context);
        s64 count=0;
        result=fsDirRead(&dir,&count,UAM_CACHE_DIRECTORY_BATCH,entries);
        if(result) {if(error)*error=EIO;okay=false;break;}
        if(count<0||count>(s64)UAM_CACHE_DIRECTORY_BATCH) {
            if(error)*error=EIO;
            okay=false;break;
        }
        if(!count)break;
        for(s64 i=0;i<count;i++) {
            if(!memchr(entries[i].name,'\0',sizeof(entries[i].name))) {
                if(error)*error=EIO;
                okay=false;break;
            }
            if(on_entry&&!on_entry(context,entries[i].name,
                (int32_t)entries[i].type,(int64_t)entries[i].file_size)) {
                okay=false;break;
            }
        }
        if(!okay)break;
    }
    if(before_close)before_close(context);
    fsDirClose(&dir);
    return okay;
}
#endif
#endif
