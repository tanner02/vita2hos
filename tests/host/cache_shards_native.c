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

/* Small limits make it possible to prove that every physical shard contributes
 * to one global budget. */
#define UAM_CACHE_MAX_BYTES 512U
#define UAM_CACHE_MAX_ENTRIES 4U

static char cache_directory[512],bypass_path[512],expected_fs_path[FS_MAX_PATH];
static FsFileSystem fake_filesystem;
static DIR *active_native_directory;
static char active_native_path[FS_MAX_PATH];
static unsigned native_open_calls,native_read_calls,native_close_calls;
static unsigned active_read_calls;
static unsigned native_max_open,native_lstat_calls,tracked_stat_calls;
static const char *fail_open_path,*fail_read_path;
static unsigned fail_read_on_call;
static int tracked_native_stat(const char *path,struct stat *info);
#define GXM_COMPILED_CACHE_DIRECTORY cache_directory
#define GXM_COMPILED_CACHE_BYPASS bypass_path
#define V2H_CACHE_SHARD_TEST
#define V2H_NATIVE_SCAN_TEST
#define stat(...) tracked_native_stat(__VA_ARGS__)
#include "../../source/gxm_compiled_cache.c"
#undef stat
#undef V2H_NATIVE_SCAN_TEST
#undef V2H_CACHE_SHARD_TEST

static int tracked_native_stat(const char *path,struct stat *info)
{++tracked_stat_calls;return stat(path,info);}

int fsdevTranslatePath(const char *path,FsFileSystem **filesystem,char *outpath)
{
    assert(!active_native_directory);
    *filesystem=&fake_filesystem;
    assert(snprintf(outpath,FS_MAX_PATH,"%s",path)>0);
    return 0;
}
Result fsFsOpenDirectory(FsFileSystem *filesystem,const char *path,uint32_t mode,FsDir *out)
{
    assert(filesystem==&fake_filesystem);
    assert(mode==(FsDirOpenMode_ReadFiles|FsDirOpenMode_ReadDirs));
    assert(!active_native_directory);
    ++native_open_calls;
    if(native_max_open<1)native_max_open=1;
    if(fail_open_path&&!strcmp(path,fail_open_path))return 1;
    assert(strlen(path)<sizeof(active_native_path));strcpy(active_native_path,path);
    active_native_directory=opendir(path);
    if(!active_native_directory)return 1;
    active_read_calls=0;
    out->position=0;
    return 0;
}
Result fsDirRead(FsDir *directory,s64 *count,size_t max_entries,FsDirectoryEntry *entries)
{
    assert(active_native_directory);
    ++native_read_calls;
    ++active_read_calls;
    if(fail_read_path&&!strcmp(active_native_path,fail_read_path)&&
        active_read_calls==fail_read_on_call) return 1;
    size_t produced=0;
    while(produced<max_entries) {
        errno=0;struct dirent *item=readdir(active_native_directory);
        if(!item) {assert(errno==0);break;}
        FsDirectoryEntry *entry=&entries[produced];memset(entry,0,sizeof(*entry));
        assert(strlen(item->d_name)<sizeof(entry->name));strcpy(entry->name,item->d_name);
        char child[FS_MAX_PATH+256];struct stat info;
        assert(snprintf(child,sizeof(child),"%s/%s",active_native_path,item->d_name)>0);
        ++native_lstat_calls;
        assert(!lstat(child,&info));
        if(S_ISDIR(info.st_mode))entry->type=FsDirEntryType_Dir;
        else if(S_ISREG(info.st_mode)) {
            entry->type=FsDirEntryType_File;
            entry->file_size=(int64_t)info.st_size;
        } else entry->type=2; /* Symlinks and special files are not scan dirs/files. */
        ++produced;
    }
    directory->position+=produced;*count=(s64)produced;return 0;
}
void fsDirClose(FsDir *directory)
{
    (void)directory;assert(active_native_directory);
    assert(!closedir(active_native_directory));active_native_directory=NULL;
    ++native_close_calls;
}

static void reset_native(void)
{
    assert(!active_native_directory);
    native_open_calls=native_read_calls=native_close_calls=native_lstat_calls=0;
    native_max_open=0;fail_open_path=fail_read_path=NULL;fail_read_on_call=0;
}
static void owned_filename(char out[54],char nibble)
{
    memcpy(out,"00000000-",9);memset(out+9,nibble,40);memcpy(out+49,".vsc",5);
}
static void make_directory(char *out,size_t capacity,const char *root,const char *name)
{
    int n=snprintf(out,capacity,"%s/%s",root,name);assert(n>0&&(size_t)n<capacity);
    assert(!mkdir(out,0700));
}
static void make_shard_directories(const char *root)
{
    for(unsigned i=0;i<16;i++) {
        char shard[3],path[768];snprintf(shard,sizeof(shard),"s%x",i);
        assert(snprintf(path,sizeof(path),"%s/%s",root,shard)>0);assert(!mkdir(path,0700));
    }
}
static void add_sized_file(const char *directory,const char *name,uint64_t size)
{
    char path[1024];int n=snprintf(path,sizeof(path),"%s/%s",directory,name);
    assert(n>0&&(size_t)n<sizeof(path));FILE *file=fopen(path,"wb");assert(file);
    if(size) {assert(!fseek(file,(long)(size-1),SEEK_SET));assert(fputc(0,file)!=EOF);}
    assert(!fclose(file));
}
static void add_temp(const char *directory,char nibble,uint64_t size)
{
    char owned[54],temporary[65];owned_filename(owned,nibble);
    assert(snprintf(temporary,sizeof(temporary),"%s.tmp-ab12cd",owned)==64);
    add_sized_file(directory,temporary,size);
}
static char identity_for_shard(char shard,char out[32])
{
    for(unsigned i=0;i<1000;i++) {
        unsigned char hash[20];int n=snprintf(out,32,"shard-identity-%u",i);assert(n>0&&n<32);
        digest(out,(size_t)n,hash);char hex[41];
        for(unsigned j=0;j<20;j++)snprintf(hex+j*2,3,"%02x",hash[j]);
        if(hex[0]==shard)return shard;
    }
    assert(!"could not choose requested identity shard");return 0;
}
static void shard_path(char out[768],const char *root,char nibble)
{assert(snprintf(out,768,"%s/s%c",root,nibble)>0);}
static bool is_shard_name(const char *name)
{return strlen(name)==2&&name[0]=='s'&&strchr("0123456789abcdef",name[1])!=NULL;}
static void reference_scan(const char *root,uint64_t *bytes,unsigned *entries)
{
    DIR *dir=opendir(root);assert(dir);struct dirent *item;*bytes=0;*entries=0;
    while((item=readdir(dir))) {
        if(!strcmp(item->d_name,".")||!strcmp(item->d_name,".."))continue;
        char path[1024];struct stat info;
        assert(snprintf(path,sizeof(path),"%s/%s",root,item->d_name)>0);
        assert(!lstat(path,&info));
        if(is_shard_name(item->d_name)&&S_ISDIR(info.st_mode)) {
            DIR *sub=opendir(path);assert(sub);struct dirent *child;
            while((child=readdir(sub))) {
                if(!strcmp(child->d_name,".")||!strcmp(child->d_name,".."))continue;
                char child_path[1200];struct stat child_info;
                assert(snprintf(child_path,sizeof(child_path),"%s/%s",path,child->d_name)>0);
                assert(!lstat(child_path,&child_info));
                if(owned_name(child->d_name)&&S_ISREG(child_info.st_mode)) {
                    *bytes+=(uint64_t)child_info.st_size;++*entries;
                }
            }
            assert(!closedir(sub));
        } else if(owned_name(item->d_name)&&S_ISREG(info.st_mode)) {
            *bytes+=(uint64_t)info.st_size;++*entries;
        }
    }
    assert(!closedir(dir));
}
static void clear_directory(const char *path)
{
    DIR *dir=opendir(path);assert(dir);struct dirent *item;
    while((item=readdir(dir))) {
        if(!strcmp(item->d_name,".")||!strcmp(item->d_name,".."))continue;
        char child[1200];struct stat info;
        assert(snprintf(child,sizeof(child),"%s/%s",path,item->d_name)>0);
        assert(!lstat(child,&info));
        if(S_ISDIR(info.st_mode))clear_directory(child);else assert(!unlink(child));
    }
    assert(!closedir(dir)&&!rmdir(path));
}
static UamCacheStoreProgress progress(void)
{UamCacheStoreProgress p;gxm_compiled_cache_store_progress(&p);return p;}
static void set_root(const char *root)
{
    assert(strlen(root)<sizeof(cache_directory));strcpy(cache_directory,root);
    assert(snprintf(expected_fs_path,sizeof(expected_fs_path),"%s",root)>0);
}
static void valid_binary(unsigned char data[32])
{
    memset(data,0,32);memcpy(data,"DKSH",4);
    data[4]=24;data[8]=24;data[12]=8;data[16]=24;
}
static void assert_done(void)
{UamCacheStoreProgress p=progress();assert(p.phase==UAM_CACHE_STORE_DONE&&p.error==0);}
static void assert_shards_cleaned(const char *root)
{
    char path[768],temporary[65],owned[54];
    assert(snprintf(owned,sizeof(owned),"00000000-0000000000000000000000000000000000000000.vsc")==53);
    assert(snprintf(temporary,sizeof(temporary),"%s.tmp-ab12cd",owned)==64);
    for(unsigned i=0;i<16;i++) {
        char shard[3];snprintf(shard,sizeof(shard),"s%x",i);
        assert(snprintf(path,sizeof(path),"%s/%s/%s",root,shard,temporary)>0);
        assert(access(path,F_OK)!=0&&errno==ENOENT);
    }
}
static void test_global_scan_and_temp_cleanup(const char *root)
{
    make_shard_directories(root);
    char duplicate[54],extra[54],shard_a[768],shard_b[768],identity[32];
    unsigned char binary[32];
    owned_filename(duplicate,'a');owned_filename(extra,'b');
    char shard=identity_for_shard('a',identity);shard_path(shard_a,root,shard);shard_path(shard_b,root,'e');
    add_sized_file(root,duplicate,35); /* Same physical cache key also exists in sA. */
    add_sized_file(shard_a,duplicate,41);add_sized_file(shard_b,extra,53);
    add_sized_file(root,"unrelated.keep",700);add_sized_file(shard_b,"unrelated.keep",800);
    char nested[1024];assert(snprintf(nested,sizeof(nested),"%s/unrelated-dir",root)>0);assert(!mkdir(nested,0700));
    add_sized_file(nested,duplicate,901);
    add_temp(root,'c',13);for(unsigned i=0;i<16;i++) {
        char shard_dir[768];snprintf(shard_dir,sizeof(shard_dir),"%s/s%x",root,i);add_temp(shard_dir,(char)('0'+i%10),7+i);
    }
    set_root(root);reset_native();valid_binary(binary);
    gxm_compiled_cache_store("native-shard-test",0,identity,binary,sizeof(binary));assert_done();
    uint64_t expected_bytes=0;unsigned expected_entries=0;reference_scan(root,&expected_bytes,&expected_entries);
    UamCacheStoreProgress p=progress();
    assert(p.owned_entries==expected_entries&&p.owned_entries==4);
    assert(budget.entries==expected_entries&&budget.bytes==expected_bytes);
    assert(native_open_calls==17&&native_close_calls==native_open_calls&&native_max_open==1);
    assert(native_read_calls>=native_open_calls&&native_lstat_calls>0);
    assert(tracked_stat_calls==1); /* Existing-target check, no per-entry host stat. */
    assert_shards_cleaned(root);
    char path[1024];assert(snprintf(path,sizeof(path),"%s/%s",root,"unrelated.keep")>0&&access(path,F_OK)==0);
    assert(snprintf(path,sizeof(path),"%s/unrelated-dir/%s",root,duplicate)>0&&access(path,F_OK)==0);
    assert(snprintf(path,sizeof(path),"%s/s%c/%s",root,shard,duplicate)>0&&access(path,F_OK)==0);
    assert(snprintf(path,sizeof(path),"%s/%s",root,duplicate)>0&&access(path,F_OK)==0);
    void *loaded=NULL;uint32_t loaded_size=0;
    assert(gxm_compiled_cache_load("native-shard-test",0,identity,&loaded,&loaded_size));
    assert(loaded_size==sizeof(binary)&&!memcmp(loaded,binary,sizeof(binary)));free(loaded);
}
static void test_global_byte_quota(const char *root)
{
    make_shard_directories(root);char shard[768],first[54],second[54],identity[32];
    unsigned char binary[32];
    identity_for_shard('3',identity);shard_path(shard,root,'3');owned_filename(first,'4');owned_filename(second,'5');
    add_sized_file(root,first,300);add_sized_file(shard,second,300);
    set_root(root);reset_native();valid_binary(binary);
    gxm_compiled_cache_store("quota-bytes",0,identity,binary,sizeof(binary));
    UamCacheStoreProgress p=progress();assert(p.phase==UAM_CACHE_STORE_FAILED&&p.error==UAM_CACHE_STORE_ERROR_BUDGET);
    assert(budget.ready&&budget.entries==2&&budget.bytes==600&&p.owned_entries==2);
    assert(native_open_calls==17&&native_close_calls==17&&native_max_open==1);
}
static void test_global_entry_quota(const char *root)
{
    make_shard_directories(root);char shard_one[768],shard_two[768],identity[32],name[54];
    unsigned char binary[32];
    identity_for_shard('c',identity);shard_path(shard_one,root,'1');shard_path(shard_two,root,'2');
    for(unsigned i=0;i<4;i++) {
        owned_filename(name,(char)('0'+i));
        add_sized_file(i==0?root:(i<3?shard_one:shard_two),name,20);
    }
    set_root(root);reset_native();valid_binary(binary);
    gxm_compiled_cache_store("quota-entries",0,identity,binary,sizeof(binary));
    UamCacheStoreProgress p=progress();assert(p.phase==UAM_CACHE_STORE_FAILED&&p.error==UAM_CACHE_STORE_ERROR_BUDGET);
    assert(budget.ready&&budget.entries==4&&budget.bytes==80&&p.owned_entries==4);
    assert(native_open_calls==17&&native_close_calls==17&&native_max_open==1);
}
static void test_root_read_failure(const char *root)
{
    make_shard_directories(root);set_root(root);reset_native();valid_binary((unsigned char[32]){0});
    fail_read_path=root;fail_read_on_call=1;
    unsigned char binary[32];valid_binary(binary);
    gxm_compiled_cache_store("root-read-fail",0,"identity",binary,sizeof(binary));
    UamCacheStoreProgress p=progress();assert(p.phase==UAM_CACHE_STORE_FAILED&&p.error==EIO);
    assert(!budget.ready&&native_open_calls==1&&native_close_calls==1&&native_max_open==1);
}
static void test_shard_read_failure(const char *root)
{
    make_shard_directories(root);char shard[768],identity[32];
    unsigned char binary[32];
    identity_for_shard('7',identity);shard_path(shard,root,'7');set_root(root);reset_native();valid_binary(binary);
    fail_read_path=shard;fail_read_on_call=2;
    gxm_compiled_cache_store("shard-read-fail",0,identity,binary,sizeof(binary));
    UamCacheStoreProgress p=progress();assert(p.phase==UAM_CACHE_STORE_FAILED&&p.error==EIO);
    /* Root, then s0 through s7; s7 fails on its second read. */
    assert(!budget.ready&&native_open_calls==9&&native_close_calls==9&&native_max_open==1);
}
int main(void)
{
    alarm(20);char temporary[]="/tmp/vita2hos-cache-shards-XXXXXX";assert(mkdtemp(temporary));
    char root[512];
    make_directory(root,sizeof(root),temporary,"success");test_global_scan_and_temp_cleanup(root);clear_directory(root);
    make_directory(root,sizeof(root),temporary,"byte-quota");test_global_byte_quota(root);clear_directory(root);
    make_directory(root,sizeof(root),temporary,"entry-quota");test_global_entry_quota(root);clear_directory(root);
    make_directory(root,sizeof(root),temporary,"root-read-failure");test_root_read_failure(root);clear_directory(root);
    make_directory(root,sizeof(root),temporary,"shard-read-failure");test_shard_read_failure(root);clear_directory(root);
    assert(!rmdir(temporary));
    puts("Native sharded cache: iterative root/shard budgets, duplicate accounting, abandoned temps, global quotas, shard load, no per-entry stat and failure close PASS");
    return 0;
}
