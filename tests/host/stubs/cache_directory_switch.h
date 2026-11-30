#ifndef TEST_CACHE_DIRECTORY_SWITCH_H
#define TEST_CACHE_DIRECTORY_SWITCH_H
#include <stddef.h>
#include <stdint.h>
#define FS_MAX_PATH 0x301

typedef uint32_t Result;
typedef int64_t s64;
typedef struct FsFileSystem { int unused; } FsFileSystem;
typedef struct FsDir { size_t position; } FsDir;
typedef struct FsDirectoryEntry {
    char name[FS_MAX_PATH];
    uint8_t pad[3];
    int8_t type;
    uint8_t pad2[3];
    int64_t file_size;
} FsDirectoryEntry;
enum { FsDirEntryType_Dir=0, FsDirEntryType_File=1 };
enum { FsDirOpenMode_ReadDirs=1, FsDirOpenMode_ReadFiles=2 };
int fsdevTranslatePath(const char *path,FsFileSystem **filesystem,char *outpath);
Result fsFsOpenDirectory(FsFileSystem *filesystem,const char *path,uint32_t mode,FsDir *out);
Result fsDirRead(FsDir *directory,s64 *count,size_t max_entries,FsDirectoryEntry *entries);
void fsDirClose(FsDir *directory);
#endif
