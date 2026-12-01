#ifndef VITA2HOS_CACHE_FILE_LAYOUT_H
#define VITA2HOS_CACHE_FILE_LAYOUT_H

#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define V2H_CACHE_SHARD_COUNT 16U
#define V2H_CACHE_SHARD_NAME_SIZE 3U

static inline int v2h_cache_shard_directory_index(const char *name)
{
    if(!name||strlen(name)!=2||name[0]!='s')return -1;
    unsigned char c=(unsigned char)name[1];
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    return -1;
}

/* A known directory came from this budget's typed root scan. The budget,
 * including this mask, assumes no external cache mutation while ready. */
static inline bool v2h_cache_ensure_shard_directory(const char *path,bool known_directory)
{
    if(!path)return false;
    if(known_directory)return true;
    if(!mkdir(path,0700))return true;
    if(errno!=EEXIST)return false;
    struct stat info;
#if defined(__SWITCH__) || defined(V2H_NATIVE_SCAN_TEST)
    if(stat(path,&info))return false;
    if(S_ISDIR(info.st_mode))return true;
#else
    if(lstat(path,&info))return false;
    if(S_ISDIR(info.st_mode)&&!S_ISLNK(info.st_mode))return true;
#endif
    errno=ENOTDIR;return false;
}

static inline int v2h_cache_shard_index(const char *filename)
{
    if(!filename || strlen(filename)!=53 || filename[8]!='-' || strcmp(filename+49,".vsc"))return -1;
    unsigned char c=(unsigned char)filename[9];
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    return -1;
}

static inline bool v2h_cache_shard_path(const char *root,const char *filename,
    char *directory,size_t directory_size,char *path,size_t path_size)
{
    int shard=v2h_cache_shard_index(filename);
    if(shard<0||!root||!directory||!path||!directory_size||!path_size)return false;
    int n=snprintf(directory,directory_size,"%s/s%x",root,(unsigned)shard);
    if(n<=0||(size_t)n>=directory_size)return false;
    n=snprintf(path,path_size,"%s/%s",directory,filename);
    return n>0&&(size_t)n<path_size;
}

#endif
