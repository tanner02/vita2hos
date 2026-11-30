#define _POSIX_C_SOURCE 200809L
#define TEST_THREADED_MUTEX
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "cache_directory_switch.h"

static char cache_directory[512],bypass_path[512],expected_fs_path[FS_MAX_PATH];
static FsFileSystem fake_filesystem;
static FsDirectoryEntry fixture[32];
static size_t fixture_count,read_calls,close_calls;
static size_t short_plan[8],short_plan_count,short_plan_pos;
static size_t fail_read_call;
static bool fail_translate,fail_open,malformed_count,negative_count,unterminated_name;
static unsigned tracked_stat_calls;
static int tracked_native_stat(const char *path,struct stat *info);
#define GXM_COMPILED_CACHE_DIRECTORY cache_directory
#define GXM_COMPILED_CACHE_BYPASS bypass_path
#define stat(...) tracked_native_stat(__VA_ARGS__)
#define V2H_NATIVE_SCAN_TEST
#include "../../source/gxm_compiled_cache.c"
#undef V2H_NATIVE_SCAN_TEST
#undef stat

static int tracked_native_stat(const char *path,struct stat *info)
{++tracked_stat_calls;return stat(path,info);}
int fsdevTranslatePath(const char *path,FsFileSystem **filesystem,char *outpath)
{
    assert(!strcmp(path,cache_directory));
    if(fail_translate)return -1; /* Deliberately leaves errno zero. */
    *filesystem=&fake_filesystem;assert(snprintf(outpath,FS_MAX_PATH,"%s",path)>0);return 0;
}
Result fsFsOpenDirectory(FsFileSystem *filesystem,const char *path,uint32_t mode,FsDir *out)
{
    assert(filesystem==&fake_filesystem&&!strcmp(path,expected_fs_path));
    assert(mode==(FsDirOpenMode_ReadFiles|FsDirOpenMode_ReadDirs));
    if(fail_open)return 1;
    out->position=0;return 0;
}
Result fsDirRead(FsDir *directory,s64 *count,size_t max_entries,FsDirectoryEntry *entries)
{
    ++read_calls;
    if(fail_read_call&&read_calls==fail_read_call)return 1;
    if(malformed_count){*count=(s64)max_entries+1;malformed_count=false;return 0;}
    if(negative_count){*count=-1;negative_count=false;return 0;}
    if(unterminated_name&&fixture_count) {
        memset(entries[0].name,'x',sizeof(entries[0].name));*count=1;unterminated_name=false;return 0;
    }
    if(directory->position>=fixture_count){*count=0;return 0;}
    size_t requested=max_entries;
    if(short_plan_pos<short_plan_count)requested=short_plan[short_plan_pos++];
    if(requested>max_entries)requested=max_entries;
    if(requested>fixture_count-directory->position)requested=fixture_count-directory->position;
    memcpy(entries,fixture+directory->position,requested*sizeof(*entries));
    directory->position+=requested;*count=(s64)requested;return 0;
}
void fsDirClose(FsDir *directory)
{(void)directory;++close_calls;}

static void add_entry(const char *name,int type,int64_t size)
{
    assert(fixture_count<sizeof(fixture)/sizeof(fixture[0]));
    FsDirectoryEntry *entry=&fixture[fixture_count++];memset(entry,0,sizeof(*entry));
    assert(strlen(name)<sizeof(entry->name));strcpy(entry->name,name);
    entry->type=(int8_t)type;entry->file_size=size;
}
static void add_sized_file(const char *directory,const char *name,uint64_t size)
{
    char path[768];assert(snprintf(path,sizeof(path),"%s/%s",directory,name)>0);
    FILE *file=fopen(path,"wb");assert(file);
    if(size) {assert(!fseek(file,(long)(size-1),SEEK_SET));assert(fputc(0,file)!=EOF);}
    assert(!fclose(file));
}
static void owned_filename(char out[54],char nibble)
{
    memcpy(out,"00000000-",9);memset(out+9,nibble,40);memcpy(out+49,".vsc",5);
}
static void make_directory(char *out,size_t capacity,const char *root,const char *name)
{
    assert(snprintf(out,capacity,"%s/%s",root,name)>0);assert(!mkdir(out,0700));
}
static void prepare_fixture(const char *directory)
{
    char first[54],second[54],temporary[65],subdir[768];
    owned_filename(first,'0');owned_filename(second,'1');
    assert(snprintf(temporary,sizeof(temporary),"%s.tmp-abcdef",first)==64);
    add_sized_file(directory,first,2000);add_sized_file(directory,second,1000);
    add_sized_file(directory,"unrelated.txt",9000);
    assert(snprintf(subdir,sizeof(subdir),"%s/subdir",directory)>0);assert(!mkdir(subdir,0700));
    add_sized_file(directory,temporary,128);
    add_entry(first,FsDirEntryType_File,2000);add_entry("subdir",FsDirEntryType_Dir,0);
    add_entry("unrelated.txt",FsDirEntryType_File,9000);add_entry(second,FsDirEntryType_File,1000);
    add_entry(temporary,FsDirEntryType_File,128);
    for(unsigned i=0;i<15;i++) {
        char noise[32];assert(snprintf(noise,sizeof(noise),"noise-%02u",i)>0);
        add_sized_file(directory,noise,1);add_entry(noise,FsDirEntryType_File,1);
    }
    char missing[54];owned_filename(missing,'2');
    add_entry(missing,FsDirEntryType_File,-1); /* POSIX stat would report ENOENT. */
}
static void posix_owned_totals(const char *path,uint64_t *bytes,unsigned *entries)
{
    DIR *dir=opendir(path);assert(dir);struct dirent *entry;*bytes=0;*entries=0;
    while((entry=readdir(dir))) {
        if(!owned_name(entry->d_name))continue;
        char child[768];struct stat info;
        assert(snprintf(child,sizeof(child),"%s/%s",path,entry->d_name)>0);
        assert(!stat(child,&info)&&S_ISREG(info.st_mode)&&info.st_size>=0);
        *bytes+=(uint64_t)info.st_size;++*entries;
    }
    assert(!closedir(dir));
}
static void clear_directory(const char *path)
{
    DIR *dir=opendir(path);assert(dir);struct dirent *entry;
    while((entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".")||!strcmp(entry->d_name,".."))continue;
        char child[768];assert(snprintf(child,sizeof(child),"%s/%s",path,entry->d_name)>0);
        if(!strcmp(entry->d_name,"subdir"))assert(!rmdir(child));else assert(!unlink(child));
    }
    assert(!closedir(dir)&&!rmdir(path));
}
static void init_reader(void)
{
    fixture_count=read_calls=close_calls=short_plan_count=short_plan_pos=0;
    fail_read_call=0;fail_translate=fail_open=malformed_count=negative_count=unterminated_name=false;
}
static void set_native_directory(const char *path)
{
    assert(strlen(path)<sizeof(cache_directory));strcpy(cache_directory,path);
    assert(snprintf(expected_fs_path,sizeof(expected_fs_path),"%s",path)>0);
}
static void write_binary(unsigned char data[32])
{
    memset(data,0,32);memcpy(data,"DKSH",4);
    for(unsigned i=0;i<4;i++)data[4+i]=(unsigned char)(24U>>(i*8));
    data[8]=24;data[12]=8;data[16]=24;
}
static UamCacheStoreProgress uam_progress(void)
{UamCacheStoreProgress p;uam_cache_store_progress_get(&p);return p;}
static UamCacheStoreProgress gxm_progress(void)
{UamCacheStoreProgress p;gxm_compiled_cache_store_progress(&p);return p;}
static void expect_done(UamCacheStoreProgress p)
{assert(p.phase==UAM_CACHE_STORE_DONE&&p.error==UAM_CACHE_STORE_ERROR_NONE);}
static void run_native_failure(const char *directory,const char *source,uint32_t expected_error,
                              unsigned expected_closes)
{
    set_native_directory(directory);assert(!access(directory,F_OK));tracked_stat_calls=0;
    gxm_compiled_cache_store("native-test",0,source,(unsigned char[32]){
        'D','K','S','H',24,0,0,0,24,0,0,0,8,0,0,0,24},32);
    UamCacheStoreProgress p=gxm_progress();
    assert(p.phase==UAM_CACHE_STORE_FAILED&&p.error==expected_error);
    assert(close_calls==expected_closes);
}
int main(void)
{
    alarm(20);unsigned char binary[32];write_binary(binary);
    char root[]="/tmp/vita2hos-native-scan-XXXXXX";assert(mkdtemp(root));
    char posix_dir[512],native_dir[512];make_directory(posix_dir,sizeof(posix_dir),root,"posix");
    make_directory(native_dir,sizeof(native_dir),root,"native");
    char first[54],temporary[65],path[768];owned_filename(first,'0');
    assert(snprintf(temporary,sizeof(temporary),"%s.tmp-abcdef",first)==64);
    add_sized_file(posix_dir,first,2000);char second[54];owned_filename(second,'1');
    add_sized_file(posix_dir,second,1000);add_sized_file(posix_dir,"unrelated.txt",9000);
    assert(snprintf(path,sizeof(path),"%s/subdir",posix_dir)>0);assert(!mkdir(path,0700));
    add_sized_file(posix_dir,temporary,128);
    for(unsigned i=0;i<15;i++) {
        char noise[32];assert(snprintf(noise,sizeof(noise),"noise-%02u",i)>0);
        add_sized_file(posix_dir,noise,1);
    }

    init_reader();set_native_directory(native_dir);prepare_fixture(native_dir);
    short_plan[0]=16;short_plan[1]=1;short_plan[2]=1;short_plan[3]=2;
    short_plan[4]=1;short_plan_count=5;
    uam_cache_store(posix_dir,"native-test",0,"seed",binary,sizeof(binary));
    UamCacheStoreProgress posix=uam_progress();expect_done(posix);
    uint64_t posix_bytes=0;unsigned posix_entries=0;
    posix_owned_totals(posix_dir,&posix_bytes,&posix_entries);
    assert(posix.owned_entries==posix_entries&&posix_entries==3);
    assert(snprintf(path,sizeof(path),"%s/%s",posix_dir,temporary)>0&&access(path,F_OK));
    tracked_stat_calls=0;
    gxm_compiled_cache_store("native-test",0,"seed",binary,sizeof(binary));
    UamCacheStoreProgress native=gxm_progress();expect_done(native);
    uint64_t native_reference_bytes=0;unsigned native_reference_entries=0;
    posix_owned_totals(native_dir,&native_reference_bytes,&native_reference_entries);
    assert(native.owned_entries==posix.owned_entries&&native.scan_entries==21);
    assert(native_reference_entries==posix_entries&&native_reference_bytes==posix_bytes);
    assert(budget.entries==native_reference_entries&&budget.bytes==native_reference_bytes);
    assert(read_calls==6&&close_calls==1);
    assert(tracked_stat_calls==1); /* Existing-target check only; no per-entry stat. */
    assert(snprintf(path,sizeof(path),"%s/%s",native_dir,temporary)>0&&access(path,F_OK));

    char failure_dir[512];
    init_reader();make_directory(failure_dir,sizeof(failure_dir),root,"translate-fail");
    set_native_directory(failure_dir);fail_translate=true;
    run_native_failure(failure_dir,"translate",EIO,0);
    init_reader();make_directory(failure_dir,sizeof(failure_dir),root,"open-fail");
    set_native_directory(failure_dir);fail_open=true;
    run_native_failure(failure_dir,"open",EIO,0);
    init_reader();make_directory(failure_dir,sizeof(failure_dir),root,"read-fail");
    set_native_directory(failure_dir);owned_filename(first,'2');
    assert(snprintf(temporary,sizeof(temporary),"%s.tmp-abcdef",first)==64);
    add_sized_file(failure_dir,temporary,64);add_entry(temporary,FsDirEntryType_File,64);
    fail_read_call=2;run_native_failure(failure_dir,"read",EIO,1);
    assert(snprintf(path,sizeof(path),"%s/%s",failure_dir,temporary)>0&&access(path,F_OK));
    init_reader();make_directory(failure_dir,sizeof(failure_dir),root,"bad-count");
    set_native_directory(failure_dir);malformed_count=true;
    run_native_failure(failure_dir,"count",EIO,1);
    init_reader();make_directory(failure_dir,sizeof(failure_dir),root,"bad-negative");
    set_native_directory(failure_dir);negative_count=true;
    run_native_failure(failure_dir,"negative",EIO,1);
    init_reader();make_directory(failure_dir,sizeof(failure_dir),root,"bad-name");
    set_native_directory(failure_dir);add_entry("placeholder",FsDirEntryType_File,1);unterminated_name=true;
    run_native_failure(failure_dir,"name",EIO,1);
    init_reader();make_directory(failure_dir,sizeof(failure_dir),root,"overflow");
    set_native_directory(failure_dir);owned_filename(first,'3');add_entry(first,FsDirEntryType_File,INT64_MAX);
    owned_filename(second,'4');add_entry(second,FsDirEntryType_File,INT64_MAX);
    char third[54];owned_filename(third,'5');add_entry(third,FsDirEntryType_File,INT64_MAX);
    run_native_failure(failure_dir,"overflow",UAM_CACHE_STORE_ERROR_BUDGET,1);

    clear_directory(posix_dir);clear_directory(native_dir);
    const char *dirs[]={"translate-fail","open-fail","read-fail","bad-count","bad-negative","bad-name","overflow"};
    for(size_t i=0;i<sizeof(dirs)/sizeof(dirs[0]);++i) {
        assert(snprintf(failure_dir,sizeof(failure_dir),"%s/%s",root,dirs[i])>0);
        clear_directory(failure_dir);
    }
    assert(!rmdir(root));
    puts("Native cache scan: short batches, EOF, filtering, metadata quotas, temp cleanup, bounded names/counts, failures and zero per-entry stat PASS");
    return 0;
}

