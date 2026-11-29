#define _POSIX_C_SOURCE 200809L
#define TEST_THREADED_MUTEX
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
static char directory[512],bypass[512];
#define GXM_COMPILED_CACHE_DIRECTORY directory
#define GXM_COMPILED_CACHE_BYPASS bypass
#define UAM_CACHE_MAX_BYTES 8192U
#define UAM_CACHE_MAX_ENTRIES 4U
#include "../../source/gxm_compiled_cache.c"
/* Linked as a separate, unchanged implementation instance. */
extern bool uam_cache_load(const char *,const char *,uint32_t,const char *,uint32_t,void **,uint32_t *);
extern void uam_cache_store(const char *,const char *,uint32_t,const char *,const void *,uint32_t);

static unsigned char binary[32];
static void put_word(unsigned offset,uint32_t value)
{for(unsigned i=0;i<4;++i)binary[offset+i]=(unsigned char)(value>>(8*i));}
static void *reader(void *unused)
{
    (void)unused;
    for(unsigned i=0;i<50;++i) {
        gxm_compiled_cache_store("revision-A",0,"raw-gxp-and-hints",binary,sizeof(binary));
        void *data=NULL;uint32_t size=0;
        assert(gxm_compiled_cache_load("revision-A",0,"raw-gxp-and-hints",&data,&size));
        assert(size==sizeof(binary) && !memcmp(data,binary,size));free(data);
    }
    return NULL;
}
int main(void)
{
    char root[]="/tmp/vita2hos-gxp-cache-XXXXXX";assert(mkdtemp(root));
    assert(snprintf(directory,sizeof(directory),"%s/cache",root)>0);
    assert(snprintf(bypass,sizeof(bypass),"%s/diagnostic",root)>0);
    memcpy(binary,"DKSH",4);put_word(4,24);put_word(8,24);put_word(12,8);put_word(16,24);put_word(20,0);
    char normal[512];assert(snprintf(normal,sizeof(normal),"%s/glsl-cache",root)>0);
    uam_cache_store(normal,"backend-A",0,"owned GLSL",binary,sizeof(binary));
    void *data=(void *)1;uint32_t size=99;
    assert(!gxm_compiled_cache_load("revision-A",0,"raw-gxp-and-hints",&data,&size) && !data && !size);
    gxm_compiled_cache_store("revision-A",0,"raw-gxp-and-hints",binary,sizeof(binary));
    assert(gxm_compiled_cache_load("revision-A",0,"raw-gxp-and-hints",&data,&size));
    assert(size==sizeof(binary) && !memcmp(data,binary,size));
    void *independent=NULL;uint32_t independent_size=0;
    assert(gxm_compiled_cache_load("revision-A",0,"raw-gxp-and-hints",&independent,&independent_size));
    assert(independent!=data && independent_size==size);memset(data,0xa5,size);
    assert(!memcmp(independent,binary,size));free(data);free(independent);
    assert(!gxm_compiled_cache_load("revision-B",0,"raw-gxp-and-hints",&data,&size) && !data && !size);
    assert(!gxm_compiled_cache_load("revision-A",4,"raw-gxp-and-hints",&data,&size));
    assert(!gxm_compiled_cache_load("revision-A",0,"changed-hints",&data,&size));
    FILE *flag=fopen(bypass,"wb");assert(flag && !fclose(flag));
    assert(!gxm_compiled_cache_load("revision-A",0,"raw-gxp-and-hints",&data,&size));
    gxm_compiled_cache_store("revision-A",0,"diagnostic-only",binary,sizeof(binary));
    assert(!unlink(bypass));
    assert(!gxm_compiled_cache_load("revision-A",0,"diagnostic-only",&data,&size));
    pthread_t threads[4];for(unsigned i=0;i<4;++i)assert(!pthread_create(&threads[i],NULL,reader,NULL));
    for(unsigned i=0;i<4;++i)assert(!pthread_join(threads[i],NULL));
    /* Corruption is a miss with no output publication, never a GPU upload. */
    DIR *folder=opendir(directory);assert(folder);struct dirent *entry;char path[768]={0};
    while((entry=readdir(folder)))if(owned_name(entry->d_name))
        assert(snprintf(path,sizeof(path),"%s/%s",directory,entry->d_name)>0);
    assert(!closedir(folder) && *path);
    FILE *file=fopen(path,"r+b");assert(file && !fseek(file,-1,SEEK_END));
    int byte=fgetc(file);assert(byte!=EOF && !fseek(file,-1,SEEK_END) && fputc(byte^0x80,file)!=EOF && !fclose(file));
    assert(!gxm_compiled_cache_load("revision-A",0,"raw-gxp-and-hints",&data,&size) && !data && !size);
    gxm_compiled_cache_store("revision-A",0,"raw-gxp-and-hints",binary,sizeof(binary));
    assert(gxm_compiled_cache_load("revision-A",0,"raw-gxp-and-hints",&data,&size));free(data);
    for(unsigned i=0;i<8;++i) {char key[32];snprintf(key,sizeof(key),"other-key-%u",i);gxm_compiled_cache_store("revision-A",0,key,binary,sizeof(binary));}
    assert(budget.entries==4 && budget.bytes<=UAM_CACHE_MAX_BYTES);
    char keep[768];assert(snprintf(keep,sizeof(keep),"%s/unrelated.txt",directory)>0);
    file=fopen(keep,"wb");assert(file && fputs("keep",file)>=0 && !fclose(file));
    folder=opendir(directory);assert(folder);
    while((entry=readdir(folder)))if(owned_name(entry->d_name)) {
        assert(snprintf(path,sizeof(path),"%s/%s",directory,entry->d_name)>0);assert(!unlink(path));
    }
    assert(!closedir(folder) && !access(keep,F_OK));assert(!unlink(keep) && !rmdir(directory));
    file=fopen(directory,"wb");assert(file && !fclose(file));
    assert(!gxm_compiled_cache_load("revision-A",0,"raw-gxp-and-hints",&data,&size));
    gxm_compiled_cache_store("revision-A",0,"raw-gxp-and-hints",binary,sizeof(binary));
    assert(!unlink(directory));
    assert(uam_cache_load(normal,"backend-A",0,"owned GLSL",UINT32_MAX,&data,&size));
    assert(size==sizeof(binary) && !memcmp(data,binary,size));free(data);
    folder=opendir(normal);assert(folder);
    while((entry=readdir(folder)))if(owned_name(entry->d_name)) {
        assert(snprintf(path,sizeof(path),"%s/%s",normal,entry->d_name)>0);assert(!unlink(path));
    }
    assert(!closedir(folder) && !rmdir(normal) && !rmdir(root));
    puts("GXP compiled cache: exact identity/stage/revision, immutable outputs, diagnostic bypass, concurrent atomic writes, corruption, capacity and I/O misses PASS");
}
