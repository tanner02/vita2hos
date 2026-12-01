#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define V2H_CACHE_SHARD_TEST 1
#define UAM_CACHE_MAX_BYTES 512U
#define UAM_CACHE_MAX_ENTRIES 3U
#include "../../source/uam_shader_cache.c"

static void reset_budget(void) { memset(&budget,0,sizeof(budget)); }
static void put32le(unsigned char *p,uint32_t value)
{ for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(value>>(8*i)); }
static void make_binary(unsigned char data[32],unsigned char marker)
{
    memset(data,0,32);memcpy(data,"DKSH",4);
    put32le(data+4,24);put32le(data+8,24);put32le(data+12,8);data[24]=marker;
}
static void cache_paths(const char *root,const char *revision,uint32_t stage,
    const char *source,char legacy[PATH_SIZE],char shard_dir[PATH_SIZE],char shard[PATH_SIZE])
{
    size_t source_length;unsigned char rev[20],src[20];
    assert(cache_key(root,revision,stage,source,legacy,&source_length,rev,src));
    char hex[41];
    for(unsigned i=0;i<20;i++)snprintf(hex+i*2,3,"%02x",src[i]);
    int n=snprintf(shard_dir,PATH_SIZE,"%s/s%c",root,hex[0]);
    assert(n>0&&(unsigned)n<PATH_SIZE);
    n=snprintf(shard,PATH_SIZE,"%s/%08x-%s.vsc",shard_dir,stage,hex);
    assert(n>0&&(unsigned)n<PATH_SIZE);
}
static void write_file(const char *path,const void *data,size_t size)
{
    FILE *file=fopen(path,"wb");assert(file);
    assert(fwrite(data,1,size,file)==size);assert(!fclose(file));
}
static void write_cache_record(const char *path,const char *revision,uint32_t stage,
    const char *source,const unsigned char *data,uint32_t size)
{
    size_t source_length=strlen(source),revision_length=strlen(revision);
    unsigned char header[HEADER_SIZE]={0},revision_sha[20],source_sha[20];
    assert(revision_length&&revision_length<=128&&source_length<=SOURCE_LIMIT);
    digest(revision,revision_length,revision_sha);digest(source,source_length,source_sha);
    memcpy(header,"V2SHDC01",8);put32(header+8,stage);
    put32(header+12,(uint32_t)source_length);put32(header+16,size);
    memcpy(header+20,revision_sha,20);memcpy(header+40,source_sha,20);
    digest(data,size,header+60);
    FILE *file=fopen(path,"wb");assert(file);
    assert(fwrite(header,1,sizeof(header),file)==sizeof(header));
    assert(fwrite(source,1,source_length,file)==source_length);
    assert(fwrite(data,1,size,file)==size);assert(!fclose(file));
}
static void expect_load(const char *root,const char *revision,uint32_t stage,
    const char *source,const unsigned char expected[32])
{
    void *data=NULL;uint32_t size=0;
    assert(uam_cache_load(root,revision,stage,source,32,&data,&size));
    assert(size==32&&!memcmp(data,expected,32));free(data);
}
static void expect_miss(const char *root,const char *revision,uint32_t stage,const char *source)
{
    void *data=(void *)1;uint32_t size=99;
    assert(!uam_cache_load(root,revision,stage,source,32,&data,&size));
    assert(!data&&!size);
}
static void remove_tree(const char *path,unsigned depth)
{
    assert(depth<5);DIR *dir=opendir(path);assert(dir);struct dirent *entry;
    while((entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".")||!strcmp(entry->d_name,".."))continue;
        char child[PATH_SIZE];int n=snprintf(child,sizeof(child),"%s/%s",path,entry->d_name);
        assert(n>0&&(size_t)n<sizeof(child));struct stat info;assert(!lstat(child,&info));
        if(S_ISDIR(info.st_mode))remove_tree(child,depth+1);
        else assert(!unlink(child));
    }
    assert(!closedir(dir)&&!rmdir(path));
}
static void new_root(char path[64],const char *name)
{ assert(snprintf(path,64,"/tmp/v2h-%s-XXXXXX",name)>0&&mkdtemp(path)); }

int main(void)
{
    unsigned char first[32],second[32];make_binary(first,0x31);make_binary(second,0x92);

    char root[64];new_root(root,"shards");reset_budget();
    char legacy[PATH_SIZE],shard_dir[PATH_SIZE],shard[PATH_SIZE];
    cache_paths(root,"revision-A",3,"identity-A",legacy,shard_dir,shard);
    uam_cache_store(root,"revision-A",3,"identity-A",first,sizeof(first));
    assert(access(shard_dir,F_OK)==0&&access(shard,F_OK)==0);
    assert(access(legacy,F_OK)!=0&&errno==ENOENT);
    expect_load(root,"revision-A",3,"identity-A",first);
    expect_miss(root,"revision-B",3,"identity-A");
    expect_miss(root,"revision-A",4,"identity-A");
    expect_miss(root,"revision-A",3,"identity-B");
    FILE *file=fopen(shard,"r+b");assert(file);assert(!fseek(file,-1,SEEK_END));
    int byte=fgetc(file);assert(byte!=EOF);assert(!fseek(file,-1,SEEK_CUR));
    assert(fputc(byte^0x80,file)!=EOF&&!fclose(file));
    expect_miss(root,"revision-A",3,"identity-A");
    remove_tree(root,0);

    new_root(root,"fallback");reset_budget();
    cache_paths(root,"revision-A",1,"identity-B",legacy,shard_dir,shard);
    write_cache_record(legacy,"revision-A",1,"identity-B",first,sizeof(first));
    assert(!mkdir(shard_dir,0700));
    write_cache_record(shard,"revision-A",1,"identity-B",second,sizeof(second));
    expect_load(root,"revision-A",1,"identity-B",second);
    file=fopen(shard,"r+b");assert(file);assert(!fseek(file,-1,SEEK_END));
    byte=fgetc(file);assert(byte!=EOF);assert(!fseek(file,-1,SEEK_CUR));
    assert(fputc(byte^1,file)!=EOF&&!fclose(file));
    expect_load(root,"revision-A",1,"identity-B",first);
    write_cache_record(shard,"revision-B",1,"identity-B",second,sizeof(second));
    expect_load(root,"revision-A",1,"identity-B",first);
    assert(!unlink(shard));expect_load(root,"revision-A",1,"identity-B",first);
    remove_tree(root,0);

    new_root(root,"cleanup");reset_budget();
    cache_paths(root,"revision-A",2,"identity-C",legacy,shard_dir,shard);
    assert(!mkdir(shard_dir,0700));
    char temporary_root[PATH_SIZE],temporary_shard[PATH_SIZE],foreign[PATH_SIZE];
    assert(snprintf(temporary_root,sizeof(temporary_root),"%s/00000000-%040d.vsc.tmp-ROOT01",root,1)>0);
    assert(snprintf(temporary_shard,sizeof(temporary_shard),"%s/00000000-%040d.vsc.tmp-SHARD1",shard_dir,2)>0);
    assert(snprintf(foreign,sizeof(foreign),"%s/notes.txt",root)>0);
    write_file(temporary_root,"orphan",6);write_file(temporary_shard,"orphan",6);
    write_file(foreign,"keep",4);
    char unrelated[PATH_SIZE],nested[PATH_SIZE],nested_owned[PATH_SIZE];
    assert(snprintf(unrelated,sizeof(unrelated),"%s/unrelated",root)>0);
    assert(snprintf(nested,sizeof(nested),"%s/nested",unrelated)>0);
    assert(!mkdir(unrelated,0700)&&!mkdir(nested,0700));
    const char *shard_name=strrchr(shard,'/');assert(shard_name);
    assert(snprintf(nested_owned,sizeof(nested_owned),"%s/%s",nested,shard_name+1)>0);
    write_file(nested_owned,first,sizeof(first));
    uam_cache_store(root,"revision-A",2,"identity-C",first,sizeof(first));
    assert(access(temporary_root,F_OK)!=0&&access(temporary_shard,F_OK)!=0);
    assert(access(foreign,F_OK)==0&&access(nested_owned,F_OK)==0);
    assert(access(shard,F_OK)==0);
    remove_tree(root,0);

    new_root(root,"global-count");reset_budget();
    char duplicate_legacy[PATH_SIZE],duplicate_dir[PATH_SIZE],duplicate_shard[PATH_SIZE];
    cache_paths(root,"revision-A",0,"duplicate",duplicate_legacy,duplicate_dir,duplicate_shard);
    assert(!mkdir(duplicate_dir,0700));
    write_cache_record(duplicate_legacy,"revision-A",0,"duplicate",first,sizeof(first));
    write_cache_record(duplicate_shard,"revision-A",0,"duplicate",second,sizeof(second));
    char other_legacy[PATH_SIZE],other_dir[PATH_SIZE],other_shard[PATH_SIZE];
    cache_paths(root,"revision-A",1,"other",other_legacy,other_dir,other_shard);
    assert(strcmp(duplicate_dir,other_dir));assert(!mkdir(other_dir,0700));
    write_file(other_shard,first,sizeof(first));
    cache_paths(root,"revision-A",2,"new-entry",legacy,shard_dir,shard);
    uam_cache_store(root,"revision-A",2,"new-entry",first,sizeof(first));
    UamCacheStoreProgress progress;uam_cache_store_progress_get(&progress);
    assert(progress.phase==UAM_CACHE_STORE_FAILED&&progress.error==UAM_CACHE_STORE_ERROR_BUDGET);
    assert(access(duplicate_legacy,F_OK)==0&&access(duplicate_shard,F_OK)==0);
    assert(access(shard,F_OK)!=0);
    remove_tree(root,0);

    new_root(root,"global-bytes");reset_budget();
    cache_paths(root,"revision-A",0,"replace",legacy,shard_dir,shard);
    assert(!mkdir(shard_dir,0700));
    unsigned char filler[200];memset(filler,0x55,sizeof(filler));
    write_file(shard,filler,sizeof(filler));
    char other_root[PATH_SIZE],other_root_dir[PATH_SIZE],other_root_shard[PATH_SIZE];
    cache_paths(root,"revision-A",1,"root-filler",other_root,other_root_dir,other_root_shard);
    (void)other_root_dir;(void)other_root_shard;
    write_file(other_root,filler,sizeof(filler));
    char other_shard_legacy[PATH_SIZE],other_shard_dir[PATH_SIZE],other_shard_path[PATH_SIZE];
    cache_paths(root,"revision-A",2,"shard-filler",other_shard_legacy,other_shard_dir,other_shard_path);
    assert(strcmp(shard_dir,other_shard_dir));assert(!mkdir(other_shard_dir,0700));
    write_file(other_shard_path,filler,sizeof(filler));
    uam_cache_store(root,"revision-A",0,"replace",first,sizeof(first));
    uam_cache_store_progress_get(&progress);
    assert(progress.phase==UAM_CACHE_STORE_FAILED&&progress.error==UAM_CACHE_STORE_ERROR_BUDGET);
    struct stat info;assert(!stat(shard,&info)&&info.st_size==(off_t)sizeof(filler));
    remove_tree(root,0);

    new_root(root,"blocked");reset_budget();
    cache_paths(root,"revision-A",0,"blocked",legacy,shard_dir,shard);
    write_file(shard_dir,"block",5);
    uam_cache_store(root,"revision-A",0,"blocked",first,sizeof(first));
    uam_cache_store_progress_get(&progress);
    assert(progress.phase==UAM_CACHE_STORE_FAILED&&progress.error!=UAM_CACHE_STORE_ERROR_NONE);
    assert(access(shard_dir,F_OK)==0&&access(shard,F_OK)!=0&&access(legacy,F_OK)!=0);
    DIR *root_dir=opendir(root);assert(root_dir);struct dirent *entry;
    while((entry=readdir(root_dir))) {
        if(!strcmp(entry->d_name,".")||!strcmp(entry->d_name,".."))continue;
        assert(!strcmp(entry->d_name,strrchr(shard_dir,'/')+1));
    }
    assert(!closedir(root_dir));remove_tree(root,0);

    new_root(root,"large-budget");reset_budget();
    cache_paths(root,"revision-A",0,"large-owned",legacy,shard_dir,shard);
    file=fopen(legacy,"wb");assert(file);
    uint64_t large_size=(uint64_t)UINT32_MAX+17U;
    assert(!ftruncate(fileno(file),(off_t)large_size)&&!fclose(file));
    uam_cache_store(root,"revision-A",0,"large-owned",first,sizeof(first));
    uam_cache_store_progress_get(&progress);
    assert(progress.phase==UAM_CACHE_STORE_FAILED&&progress.error==UAM_CACHE_STORE_ERROR_BUDGET);
    assert(budget.ready&&budget.bytes==large_size&&budget.entries==1);
    remove_tree(root,0);

    new_root(root,"symlink");reset_budget();
    char outside[64];new_root(outside,"outside");
    cache_paths(root,"revision-A",0,"symlink",legacy,shard_dir,shard);
    assert(!symlink(outside,shard_dir));
    uam_cache_store(root,"revision-A",0,"symlink",first,sizeof(first));
    uam_cache_store_progress_get(&progress);
    assert(progress.phase==UAM_CACHE_STORE_FAILED);
    struct stat link_info;assert(!lstat(shard_dir,&link_info)&&S_ISLNK(link_info.st_mode));
    assert(access(shard,F_OK)!=0&&access(legacy,F_OK)!=0);
    remove_tree(root,0);remove_tree(outside,0);

    char long_root[PATH_SIZE+80];memset(long_root,'x',sizeof(long_root));
    long_root[0]='/';long_root[sizeof(long_root)-1]='\0';
    reset_budget();uam_cache_store(long_root,"revision-A",0,"long",first,sizeof(first));
    uam_cache_store_progress_get(&progress);
    assert(progress.phase==UAM_CACHE_STORE_FAILED&&progress.error==UAM_CACHE_STORE_ERROR_INVALID_KEY);
    expect_miss(long_root,"revision-A",0,"long");
    puts("Cache shards: selection, integrity fallback, root+shard global budgets, temp cleanup, blocked directories and path bounds PASS");
    return 0;
}
