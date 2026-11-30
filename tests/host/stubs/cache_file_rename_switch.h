#ifndef TEST_CACHE_FILE_RENAME_SWITCH_H
#define TEST_CACHE_FILE_RENAME_SWITCH_H
#include <stddef.h>
#include <stdint.h>

#define FS_MAX_PATH 0x301
typedef uint32_t Result;
typedef struct FsFileSystem { unsigned id; } FsFileSystem;

int fsdevTranslatePath(const char *path,FsFileSystem **filesystem,char *outpath);
Result fsFsRenameFile(FsFileSystem *filesystem,const char *from,const char *to);
#endif
