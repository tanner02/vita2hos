#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "uam_shader_cache.h"
#include "uam_dksh.h"
#include "vita_sha1.h"
#include "cache_directory_scan.h"
#include "cache_file_layout.h"
#include "cache_file_rename.h"
#ifdef VITA2HOS_CACHE_STORE_TIMING
#ifndef V2H_CACHE_STORE_TIMING_STORE
#define V2H_CACHE_STORE_TIMING_STORE "uam"
#endif
#ifndef V2H_CACHE_STORE_TIMING_NOW_NS
#define V2H_CACHE_STORE_TIMING_NOW_NS() armTicksToNs(armGetSystemTick())
#endif
#ifndef V2H_CACHE_STORE_TIMING_EMIT
#ifdef __SWITCH__
#include "netlog.h"
#define V2H_CACHE_STORE_TIMING_EMIT(record,size) ((void)netlog_write((record),(size)))
#else
#define V2H_CACHE_STORE_TIMING_EMIT(record,size) ((void)(record),(void)(size))
#endif
#endif
#include "cache_store_timing.h"
#endif

#ifndef UAM_CACHE_MAX_BYTES
#define UAM_CACHE_MAX_BYTES (128U*1024U*1024U)
#endif
#ifndef UAM_CACHE_MAX_ENTRIES
#define UAM_CACHE_MAX_ENTRIES 16384U
#endif
#define SOURCE_LIMIT (2U*1024U*1024U)
#define BINARY_LIMIT (8U*1024U*1024U)
#define HEADER_SIZE 80U
#define PATH_SIZE 768U

static struct { char directory[PATH_SIZE];uint64_t bytes;unsigned entries;uint16_t shards;bool ready; } budget;

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "cache progress requires lock-free 32-bit atomics");
static atomic_uint store_phase = ATOMIC_VAR_INIT(UAM_CACHE_STORE_IDLE);
static atomic_uint store_scan_entries = ATOMIC_VAR_INIT(0);
static atomic_uint store_owned_entries = ATOMIC_VAR_INIT(0);
static atomic_uint store_error = ATOMIC_VAR_INIT(UAM_CACHE_STORE_ERROR_NONE);

static void progress_phase(uint32_t phase)
{
#ifdef VITA2HOS_CACHE_STORE_TIMING
    v2h_cache_store_timing_phase(phase);
#endif
    atomic_store_explicit(&store_phase,phase,memory_order_relaxed);
}
static void progress_finish(uint32_t phase,uint32_t error)
{
    atomic_store_explicit(&store_error,error,memory_order_relaxed);
    progress_phase(phase);
#ifdef VITA2HOS_CACHE_STORE_TIMING
    v2h_cache_store_timing_finish(error);
#endif
}
static void progress_increment(atomic_uint *counter)
{
    unsigned value=atomic_load_explicit(counter,memory_order_relaxed);
    while(value!=UINT32_MAX&&!atomic_compare_exchange_weak_explicit(
        counter,&value,value+1,memory_order_relaxed,memory_order_relaxed)) {}
}
void uam_cache_store_progress_get(UamCacheStoreProgress *progress)
{
    if(!progress)return;
    progress->phase=atomic_load_explicit(&store_phase,memory_order_relaxed);
    progress->scan_entries=atomic_load_explicit(&store_scan_entries,memory_order_relaxed);
    progress->owned_entries=atomic_load_explicit(&store_owned_entries,memory_order_relaxed);
    progress->error=atomic_load_explicit(&store_error,memory_order_relaxed);
}
static bool scan_failure(uint32_t error)
{ progress_finish(UAM_CACHE_STORE_FAILED,error);return false; }
static void digest(const void *data,size_t size,unsigned char out[20])
{ VitaSha1 sha;vita_sha1_init(&sha);vita_sha1_update(&sha,data,size);vita_sha1_finish(&sha,out); }
static void put32(unsigned char *p,uint32_t n)
{ for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(i*8)); }
static bool cache_key(const char *directory,const char *revision,uint32_t stage,const char *source,
    char path[PATH_SIZE],size_t *length,unsigned char rev[20],unsigned char src[20])
{
    if(!directory||!revision||!source)return false;
    *length=strnlen(source,SOURCE_LIMIT+1U);
    size_t rev_length=strnlen(revision,129);
    if(*length>SOURCE_LIMIT||!rev_length||rev_length>128)return false;
    digest(revision,rev_length,rev);digest(source,*length,src);
    char hex[41];for(unsigned i=0;i<20;i++)snprintf(hex+i*2,3,"%02x",src[i]);
    int n=snprintf(path,PATH_SIZE,"%s/%08x-%s.vsc",directory,stage,hex);
    return n>0&&(unsigned)n<PATH_SIZE;
}

static bool load_path(const char *path,size_t length,const unsigned char rev[20],
    const unsigned char src[20],uint32_t stage,const char *source,uint32_t capacity,
    void **output,uint32_t *size)
{
    FILE *file=fopen(path,"rb");if(!file)return false;
    unsigned char header[HEADER_SIZE];
    void *data=NULL;bool ok=false;uint32_t bytes=0;
    if(fread(header,1,sizeof(header),file)!=sizeof(header)||memcmp(header,"V2SHDC01",8)||
        uam_read_u32(header+8)!=stage||uam_read_u32(header+12)!=length||
        memcmp(header+20,rev,20)||memcmp(header+40,src,20))goto done;
    bytes=uam_read_u32(header+16);
    if(bytes<24||bytes>BINARY_LIMIT||bytes>capacity)goto done;
    struct stat info;
    if(fstat(fileno(file),&info)||!S_ISREG(info.st_mode)||info.st_size<0||
        (uint64_t)info.st_size!=HEADER_SIZE+(uint64_t)length+bytes)goto done;
    unsigned char chunk[4096];
    for(size_t offset=0;offset<length;) {
        size_t n=length-offset;if(n>sizeof(chunk))n=sizeof(chunk);
        if(fread(chunk,1,n,file)!=n||memcmp(chunk,source+offset,n))goto done;
        offset+=n;
    }
    data=malloc(bytes);if(!data)goto done;
    unsigned char actual[20];
    if(fread(data,1,bytes,file)!=bytes||!uam_dksh_valid(data,bytes))goto done;
    digest(data,bytes,actual);if(memcmp(actual,header+60,20))goto done;
    ok=true;
done:
    if(fclose(file))ok=false;
    if(ok){*output=data;*size=bytes;}else free(data);
    return ok;
}

bool uam_cache_load(const char *directory,const char *revision,uint32_t stage,
    const char *source,uint32_t capacity,void **output,uint32_t *size)
{
    if(output)*output=NULL;
    if(size)*size=0;
    if(!output||!size||!capacity)return false;
    char flat_path[PATH_SIZE],shard_directory[PATH_SIZE],shard_path[PATH_SIZE];
    size_t length;unsigned char rev[20],src[20];
    if(!cache_key(directory,revision,stage,source,flat_path,&length,rev,src))return false;
    const char *filename=strrchr(flat_path,'/');filename=filename?filename+1:flat_path;
    if(v2h_cache_shard_path(directory,filename,shard_directory,sizeof(shard_directory),
        shard_path,sizeof(shard_path))) {
        void *shard_data=NULL;uint32_t shard_size=0;
        if(load_path(shard_path,length,rev,src,stage,source,capacity,&shard_data,&shard_size)) {
            *output=shard_data;*size=shard_size;return true;
        }
    }
    return load_path(flat_path,length,rev,src,stage,source,capacity,output,size);
}

static bool owned_name(const char *name)
{
    if(strlen(name)!=53||name[8]!='-'||strcmp(name+49,".vsc"))return false;
    for(unsigned i=0;i<49;i++) {
        if(i==8)continue;
        if(!((name[i]>='0'&&name[i]<='9')||(name[i]>='a'&&name[i]<='f')))return false;
    }
    return true;
}
static bool owned_temporary(const char *name)
{
    if(strlen(name)!=64||memcmp(name+53,".tmp-",5))return false;
    char prefix[54];memcpy(prefix,name,53);prefix[53]=0;
    if(!owned_name(prefix))return false;
    return true;
}
#if defined(__SWITCH__) || defined(V2H_NATIVE_SCAN_TEST)
typedef struct {
    uint32_t error;
    const char *directory;
    bool root;
} NativeBudgetScan;
static void native_scan_before_read(void *context)
{ (void)context;progress_phase(UAM_CACHE_STORE_SCAN_READ); }
static void native_scan_before_close(void *context)
{ (void)context;progress_phase(UAM_CACHE_STORE_SCAN_CLOSE); }
static bool native_scan_entry(void *opaque,const char *name,int32_t type,int64_t size)
{
    NativeBudgetScan *scan=opaque;
    progress_increment(&store_scan_entries);
    if(scan->root) {
        int shard=v2h_cache_shard_directory_index(name);
        if(shard>=0) {
            if(type==FsDirEntryType_Dir)budget.shards|=(uint16_t)(1U<<shard);
            return true;
        }
    }
    if(!owned_name(name)&&!owned_temporary(name))return true;
    char path[PATH_SIZE];int n=snprintf(path,sizeof(path),"%s/%s",scan->directory,name);
    if(n<=0||(unsigned)n>=sizeof(path))return true;
    if(owned_temporary(name)) {
        if(!unlink(path)||errno==ENOENT)return true;
    }
    progress_phase(UAM_CACHE_STORE_SCAN_STAT);
    if(type!=FsDirEntryType_File||size<0)return true;
    if(budget.bytes>UINT64_MAX-(uint64_t)size||budget.entries==UINT32_MAX) {
        scan->error=UAM_CACHE_STORE_ERROR_BUDGET;return false;
    }
    budget.bytes+=(uint64_t)size;budget.entries++;
    atomic_store_explicit(&store_owned_entries,budget.entries,memory_order_relaxed);
    return true;
}
#endif

#if !defined(__SWITCH__) && !defined(V2H_NATIVE_SCAN_TEST)
static bool budget_add_file(uint64_t size)
{
    if(budget.bytes>UINT64_MAX-(uint64_t)size||budget.entries==UINT32_MAX)return false;
    budget.bytes+=(uint64_t)size;++budget.entries;
    atomic_store_explicit(&store_owned_entries,budget.entries,memory_order_relaxed);
    return true;
}
#endif

#if defined(__SWITCH__) || defined(V2H_NATIVE_SCAN_TEST)
static bool scan_native_directory(const char *directory,bool root,uint32_t *error)
{
    NativeBudgetScan scan={.directory=directory,.root=root};uint32_t native_error=0;
    if(!uam_cache_directory_scan_native(directory,native_scan_entry,native_scan_before_read,
        native_scan_before_close,&scan,&native_error)) {
        if(error)*error=scan.error?scan.error:(native_error?native_error:(uint32_t)EIO);
        return false;
    }
    return true;
}
#else
static bool scan_posix_directory(const char *directory,bool root,uint32_t *error)
{
    DIR *dir=opendir(directory);
    if(!dir){if(error)*error=(uint32_t)errno;return false;}
    struct dirent *entry;int read_error=0;
    for(;;) {
        progress_phase(UAM_CACHE_STORE_SCAN_READ);
        errno=0;entry=readdir(dir);
        if(!entry){read_error=errno;break;}
        progress_increment(&store_scan_entries);
        if(root) {
            int shard=v2h_cache_shard_directory_index(entry->d_name);
            if(shard>=0) {
                char path[PATH_SIZE];struct stat info;
                int n=snprintf(path,sizeof(path),"%s/%s",directory,entry->d_name);
                if(n>0&&(size_t)n<sizeof(path)) {
                    if(lstat(path,&info)) {
                        if(errno!=ENOENT){if(error)*error=(uint32_t)errno;closedir(dir);return false;}
                    } else if(S_ISDIR(info.st_mode)&&!S_ISLNK(info.st_mode))
                        budget.shards|=(uint16_t)(1U<<shard);
                }
                continue;
            }
        }
        if(!owned_name(entry->d_name)&&!owned_temporary(entry->d_name))continue;
        char path[PATH_SIZE];int n=snprintf(path,sizeof(path),"%s/%s",directory,entry->d_name);
        struct stat info;
        if(n<=0||(size_t)n>=sizeof(path))continue;
        /* Calls are serialized and a directory scan precedes temp creation, so
         * matching files are abandoned writes from an interrupted process. */
        if(owned_temporary(entry->d_name)&&!unlink(path))continue;
        progress_phase(UAM_CACHE_STORE_SCAN_STAT);
        if(stat(path,&info)) {
            if(errno==ENOENT)continue;
            int stat_error=errno;progress_phase(UAM_CACHE_STORE_SCAN_CLOSE);closedir(dir);
            if(error)*error=(uint32_t)stat_error;
            return false;
        }
        if(!S_ISREG(info.st_mode)||info.st_size<0)continue;
        if(!budget_add_file((uint64_t)info.st_size)) {
            progress_phase(UAM_CACHE_STORE_SCAN_CLOSE);closedir(dir);
            if(error)*error=UAM_CACHE_STORE_ERROR_BUDGET;
            return false;
        }
    }
    progress_phase(UAM_CACHE_STORE_SCAN_CLOSE);
    bool close_failed=closedir(dir)!=0;int close_error=close_failed?errno:0;
    if(close_failed||read_error) {
        if(error)*error=(uint32_t)(read_error?read_error:close_error);
        return false;
    }
    return true;
}
#endif

static bool scan_budget(const char *directory)
{
    progress_phase(UAM_CACHE_STORE_SCAN_OPEN);
    if(budget.ready&&!strcmp(budget.directory,directory)) {
        atomic_store_explicit(&store_owned_entries,budget.entries,memory_order_relaxed);
        return true;
    }
    budget.ready=false;budget.bytes=0;budget.entries=0;budget.shards=0;
    if(strlen(directory)>=sizeof(budget.directory))
        return scan_failure(UAM_CACHE_STORE_ERROR_PATH);
    strcpy(budget.directory,directory);
#if defined(__SWITCH__) || defined(V2H_NATIVE_SCAN_TEST)
    uint32_t error=0;
    if(!scan_native_directory(directory,true,&error))return scan_failure(error?error:(uint32_t)EIO);
    for(unsigned shard=0;shard<V2H_CACHE_SHARD_COUNT;shard++)if(budget.shards&(1U<<shard)) {
        char shard_directory[PATH_SIZE];int n=snprintf(shard_directory,sizeof(shard_directory),"%s/s%x",directory,shard);
        if(n<=0||(size_t)n>=sizeof(shard_directory))return scan_failure(UAM_CACHE_STORE_ERROR_PATH);
        if(!scan_native_directory(shard_directory,false,&error))return scan_failure(error?error:(uint32_t)EIO);
    }
    budget.ready=true;return true;
#else
    uint32_t error=0;
    if(!scan_posix_directory(directory,true,&error))return scan_failure(error?error:(uint32_t)EIO);
    for(unsigned shard=0;shard<V2H_CACHE_SHARD_COUNT;shard++)if(budget.shards&(1U<<shard)) {
        char shard_directory[PATH_SIZE];int n=snprintf(shard_directory,sizeof(shard_directory),"%s/s%x",directory,shard);
        if(n<=0||(size_t)n>=sizeof(shard_directory))return scan_failure(UAM_CACHE_STORE_ERROR_PATH);
        if(!scan_posix_directory(shard_directory,false,&error))return scan_failure(error?error:(uint32_t)EIO);
    }
    budget.ready=true;return true;
#endif
}

void uam_cache_store(const char *directory,const char *revision,uint32_t stage,
    const char *source,const void *data,uint32_t size)
{
#ifdef VITA2HOS_CACHE_STORE_TIMING
    v2h_cache_store_timing_begin();
#endif
    progress_phase(UAM_CACHE_STORE_VALIDATE);
    atomic_store_explicit(&store_scan_entries,0,memory_order_relaxed);
    atomic_store_explicit(&store_owned_entries,0,memory_order_relaxed);
    atomic_store_explicit(&store_error,UAM_CACHE_STORE_ERROR_NONE,memory_order_relaxed);
    if(size>BINARY_LIMIT||!uam_dksh_valid(data,size)) {
        progress_finish(UAM_CACHE_STORE_FAILED,UAM_CACHE_STORE_ERROR_INVALID_DATA);return;
    }
    char path[PATH_SIZE];
#if defined(__SWITCH__) || defined(V2H_CACHE_SHARD_TEST)
    char shard_directory[PATH_SIZE],shard_path[PATH_SIZE];
#endif
    size_t length;unsigned char rev[20],src[20],header[HEADER_SIZE]={0};
    if(!cache_key(directory,revision,stage,source,path,&length,rev,src)) {
        progress_finish(UAM_CACHE_STORE_FAILED,UAM_CACHE_STORE_ERROR_INVALID_KEY);return;
    }
#if defined(__SWITCH__) || defined(V2H_CACHE_SHARD_TEST)
    const char *filename=strrchr(path,'/');filename=filename?filename+1:path;
    if(!v2h_cache_shard_path(directory,filename,shard_directory,sizeof(shard_directory),
        shard_path,sizeof(shard_path))) {
        progress_finish(UAM_CACHE_STORE_FAILED,UAM_CACHE_STORE_ERROR_PATH);return;
    }
#endif
    progress_phase(UAM_CACHE_STORE_MKDIR);
    if(mkdir(directory,0700)&&errno!=EEXIST) {
        int error=errno;progress_finish(UAM_CACHE_STORE_FAILED,(uint32_t)error);return;
    }
    if(!scan_budget(directory))return;
#if defined(__SWITCH__) || defined(V2H_CACHE_SHARD_TEST)
    int shard=v2h_cache_shard_directory_index(strrchr(shard_directory,'/')?
        strrchr(shard_directory,'/')+1:shard_directory);
    if(shard<0||!v2h_cache_ensure_shard_directory(shard_directory,
        (budget.shards&(1U<<shard))!=0)) {
        progress_finish(UAM_CACHE_STORE_FAILED,UAM_CACHE_STORE_ERROR_PATH);return;
    }
    budget.shards|=(uint16_t)(1U<<shard);
    memcpy(path,shard_path,strlen(shard_path)+1);
#endif
    progress_phase(UAM_CACHE_STORE_SCAN_STAT);
    struct stat previous;bool exists=!stat(path,&previous)&&S_ISREG(previous.st_mode)&&previous.st_size>=0;
    uint64_t old_size=exists?(uint64_t)previous.st_size:0;
    uint64_t retained=budget.bytes>=old_size?budget.bytes-old_size:budget.bytes;
    uint64_t entry_size=HEADER_SIZE+(uint64_t)length+size;
    if(retained>UAM_CACHE_MAX_BYTES||entry_size>UAM_CACHE_MAX_BYTES-retained||
        (!exists&&budget.entries>=UAM_CACHE_MAX_ENTRIES)) {
        progress_finish(UAM_CACHE_STORE_FAILED,UAM_CACHE_STORE_ERROR_BUDGET);return;
    }
    char temporary[PATH_SIZE+16];
    int n=snprintf(temporary,sizeof(temporary),"%s.tmp-XXXXXX",path);
    if(n<=0||(unsigned)n>=sizeof(temporary)) {
        progress_finish(UAM_CACHE_STORE_FAILED,UAM_CACHE_STORE_ERROR_PATH);return;
    }
    progress_phase(UAM_CACHE_STORE_TEMP_OPEN);
    int fd=mkstemp(temporary);
    if(fd<0) {int error=errno;progress_finish(UAM_CACHE_STORE_FAILED,(uint32_t)error);return;}
    FILE *file=fdopen(fd,"wb");
    if(!file) {
        int error=errno;close(fd);unlink(temporary);progress_finish(UAM_CACHE_STORE_FAILED,(uint32_t)error);return;
    }
    memcpy(header,"V2SHDC01",8);put32(header+8,stage);put32(header+12,(uint32_t)length);put32(header+16,size);
    memcpy(header+20,rev,20);memcpy(header+40,src,20);digest(data,size,header+60);
    progress_phase(UAM_CACHE_STORE_WRITE);
    errno=0;
    bool ok=fwrite(header,1,sizeof(header),file)==sizeof(header)&&
        fwrite(source,1,length,file)==length&&fwrite(data,1,size,file)==size;
    uint32_t error=ok?UAM_CACHE_STORE_ERROR_NONE:
        (errno?(uint32_t)errno:UAM_CACHE_STORE_ERROR_WRITE);
    progress_phase(UAM_CACHE_STORE_CLOSE);
    errno=0;
    if(fclose(file)) {ok=false;error=errno?(uint32_t)errno:UAM_CACHE_STORE_ERROR_CLOSE;}
    if(ok) {
        progress_phase(UAM_CACHE_STORE_RENAME);
        if(rename(temporary,path)) {
            int rename_error=errno;
            /* Some SD filesystem backends cannot replace an existing name. */
            if(rename_error==EEXIST&&exists) {
#ifdef VITA2HOS_CACHE_STORE_TIMING
                v2h_cache_store_timing_note_rename_eexist();
#endif
                if(!unlink(path)) {
                    budget.bytes=retained;if(budget.entries)budget.entries--;exists=false;
                    if(uam_cache_rename_known_file_retry(temporary,path)) {ok=false;error=errno?(uint32_t)errno:UAM_CACHE_STORE_ERROR_RENAME;}
                } else {ok=false;error=rename_error?(uint32_t)rename_error:UAM_CACHE_STORE_ERROR_RENAME;}
            } else {ok=false;error=rename_error?(uint32_t)rename_error:UAM_CACHE_STORE_ERROR_RENAME;}
        }
    }
    if(ok) {
        budget.bytes=retained+entry_size;if(!exists)budget.entries++;
        atomic_store_explicit(&store_owned_entries,budget.entries,memory_order_relaxed);
        progress_finish(UAM_CACHE_STORE_DONE,UAM_CACHE_STORE_ERROR_NONE);
    } else {
        unlink(temporary);progress_finish(UAM_CACHE_STORE_FAILED,error);
    }
}
