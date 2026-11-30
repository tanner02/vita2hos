#define _POSIX_C_SOURCE 200809L
#define TEST_THREADED_MUTEX
#include <assert.h>
#include <signal.h>
#include <dirent.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char cache_directory[512],bypass_path[512];
static pthread_mutex_t scan_mutex=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t scan_changed=PTHREAD_COND_INITIALIZER;
static bool block_second_read,scan_blocked,release_scan;
static unsigned read_calls;
static struct dirent *cache_store_test_readdir(DIR *directory);
#define GXM_COMPILED_CACHE_DIRECTORY cache_directory
#define GXM_COMPILED_CACHE_BYPASS bypass_path
#define readdir cache_store_test_readdir
#include "../../source/gxm_compiled_cache.c"
#undef readdir

static struct dirent *cache_store_test_readdir(DIR *directory)
{
    struct dirent *entry=readdir(directory);
    assert(!pthread_mutex_lock(&scan_mutex));
    ++read_calls;
    if(block_second_read&&read_calls==2) {
        scan_blocked=true;assert(!pthread_cond_broadcast(&scan_changed));
        while(!release_scan)assert(!pthread_cond_wait(&scan_changed,&scan_mutex));
    }
    assert(!pthread_mutex_unlock(&scan_mutex));return entry;
}

static unsigned char binary[32];
static void put_word(unsigned offset,uint32_t value)
{for(unsigned i=0;i<4;++i)binary[offset+i]=(unsigned char)(value>>(8*i));}
static void *store_thread(void *unused)
{
    (void)unused;gxm_compiled_cache_store("gxp-revision",0,"gxp-identity",binary,sizeof(binary));return NULL;
}
static void expect_done(UamCacheStoreProgress p)
{assert(p.phase==UAM_CACHE_STORE_DONE&&p.error==UAM_CACHE_STORE_ERROR_NONE);}
static void clear_directory(const char *path)
{
    DIR *dir=opendir(path);assert(dir);struct dirent *entry;
    while((entry=readdir(dir))) {
        if(!strcmp(entry->d_name,".")||!strcmp(entry->d_name,".."))continue;
        char child[768];assert(snprintf(child,sizeof(child),"%s/%s",path,entry->d_name)>0);
        assert(!unlink(child));
    }
    assert(!closedir(dir)&&!rmdir(path));
}
int main(void)
{
    alarm(20);
    char root[]="/tmp/vita2hos-cache-progress-XXXXXX";assert(mkdtemp(root));
    assert(snprintf(cache_directory,sizeof(cache_directory),"%s/gxp",root)>0);
    assert(snprintf(bypass_path,sizeof(bypass_path),"%s/bypass",root)>0);
    char uam_directory[512];assert(snprintf(uam_directory,sizeof(uam_directory),"%s/uam",root)>0);
    memcpy(binary,"DKSH",4);put_word(4,24);put_word(8,24);put_word(12,8);put_word(16,24);put_word(20,0);

    uam_cache_store(uam_directory,"uam-revision",0,"uam-identity",binary,sizeof(binary));
    UamCacheStoreProgress uam_before;uam_cache_store_progress_get(&uam_before);expect_done(uam_before);
    assert(uam_before.owned_entries==1);

    assert(!pthread_mutex_lock(&scan_mutex));block_second_read=true;read_calls=0;
    assert(!pthread_mutex_unlock(&scan_mutex));
    pthread_t writer;assert(!pthread_create(&writer,NULL,store_thread,NULL));
    assert(!pthread_mutex_lock(&scan_mutex));
    while(!scan_blocked)assert(!pthread_cond_wait(&scan_changed,&scan_mutex));
    assert(!pthread_mutex_unlock(&scan_mutex));

    UamCacheStoreProgress gxp;memset(&gxp,0,sizeof(gxp));gxm_compiled_cache_store_progress(&gxp);
    assert(gxp.phase==UAM_CACHE_STORE_SCAN_READ&&gxp.scan_entries>=1);
    assert(gxp.error==UAM_CACHE_STORE_ERROR_NONE);
    UamCacheStoreProgress uam_during;uam_cache_store_progress_get(&uam_during);
    expect_done(uam_during);assert(uam_during.owned_entries==uam_before.owned_entries);

    assert(!pthread_mutex_lock(&scan_mutex));release_scan=true;
    assert(!pthread_cond_broadcast(&scan_changed));assert(!pthread_mutex_unlock(&scan_mutex));
    assert(!pthread_join(writer,NULL));
    gxm_compiled_cache_store_progress(&gxp);expect_done(gxp);assert(gxp.owned_entries==1);
    uam_cache_store_progress_get(&uam_during);expect_done(uam_during);
    assert(uam_during.owned_entries==uam_before.owned_entries);

    uam_cache_store(NULL,"revision",0,"identity",binary,sizeof(binary));
    uam_cache_store_progress_get(&uam_during);
    assert(uam_during.phase==UAM_CACHE_STORE_FAILED&&
        uam_during.error==UAM_CACHE_STORE_ERROR_INVALID_KEY);
    clear_directory(uam_directory);clear_directory(cache_directory);assert(!rmdir(root));
    puts("Cache store progress: independent UAM/GXM atomics, nonblocking in-flight scan snapshot, terminal/error reporting PASS");
    return 0;
}
