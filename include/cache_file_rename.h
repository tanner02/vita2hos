#ifndef VITA2HOS_CACHE_FILE_RENAME_H
#define VITA2HOS_CACHE_FILE_RENAME_H

#include <errno.h>
#include <stdio.h>
#include <unistd.h>

#if defined(__SWITCH__) || defined(V2H_NATIVE_RENAME_TEST)
#ifdef V2H_NATIVE_RENAME_TEST
#include "cache_file_rename_switch.h"
#else
#include <switch.h>
#endif

/* The temp is a closed regular file created by mkstemp. The cache store calls
 * this only after checking and unlinking a regular prior target. Keep the
 * generic POSIX path for translation and filesystem errors so errno and fsdev
 * diagnostics stay on the SDK path. */
static int uam_cache_rename_known_file_retry(const char *from,const char *to)
{
    int saved_errno=errno;
    FsFileSystem *from_fs=NULL,*to_fs=NULL;
    char from_path[FS_MAX_PATH],to_path[FS_MAX_PATH];
    if(fsdevTranslatePath(from,&from_fs,from_path)||!from_fs||
       fsdevTranslatePath(to,&to_fs,to_path)||!to_fs||from_fs!=to_fs) {
        errno=saved_errno;
        return rename(from,to);
    }
    Result result=fsFsRenameFile(from_fs,from_path,to_path);
    if(!result) {errno=saved_errno;return 0;}
    errno=saved_errno;
    return rename(from,to);
}
#else
static int uam_cache_rename_known_file_retry(const char *from,const char *to)
{ return rename(from,to); }
#endif

#endif
