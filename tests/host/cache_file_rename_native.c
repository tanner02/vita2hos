#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "cache_file_rename_switch.h"

static FsFileSystem filesystem_a={1},filesystem_b={2};
static unsigned translate_calls,native_calls,posix_calls,unlink_calls,close_calls;
static unsigned fail_translation,null_filesystem_at;
static bool cross_filesystem;
static Result native_result;
static int posix_result,posix_error;
static const char *expected_from="sdmc:/cache/temporary";
static const char *expected_to="sdmc:/cache/target";

int fsdevTranslatePath(const char *path,FsFileSystem **filesystem,char *outpath)
{
    ++translate_calls;
    if((unsigned)translate_calls==fail_translation) {errno=EACCES;return -1;}
    if((unsigned)translate_calls==null_filesystem_at) {*filesystem=NULL;return 0;}
    *filesystem=(cross_filesystem&&(translate_calls==2))?&filesystem_b:&filesystem_a;
    assert(snprintf(outpath,FS_MAX_PATH,"translated:%s",path)>0);
    return 0;
}
Result fsFsRenameFile(FsFileSystem *filesystem,const char *from,const char *to)
{
    ++native_calls;assert(filesystem==&filesystem_a);
    assert(!strcmp(from,"translated:sdmc:/cache/temporary"));
    assert(!strcmp(to,"translated:sdmc:/cache/target"));
    if(native_result)errno=EIO;
    return native_result;
}

static int fixture_rename(const char *from,const char *to);
int fixture_unlink(const char *path);
int fixture_close(int fd);
#define V2H_NATIVE_RENAME_TEST 1
#define rename(from,to) fixture_rename((from),(to))
#define unlink(path) fixture_unlink((path))
#define close(fd) fixture_close((fd))
#include "../../include/cache_file_rename.h"
#undef close
#undef unlink
#undef rename
#undef V2H_NATIVE_RENAME_TEST

static int fixture_rename(const char *from,const char *to)
{
    ++posix_calls;assert(!strcmp(from,expected_from));assert(!strcmp(to,expected_to));
    if(posix_result)errno=posix_error;
    return posix_result;
}
int fixture_unlink(const char *path)
{ (void)path;++unlink_calls;errno=EPERM;return -1; }
int fixture_close(int fd)
{ (void)fd;++close_calls;errno=EPERM;return -1; }

static void reset(void)
{
    translate_calls=native_calls=posix_calls=unlink_calls=close_calls=0;
    fail_translation=null_filesystem_at=0;cross_filesystem=false;native_result=0;
    posix_result=0;posix_error=0;errno=EINTR;
}
static void assert_fallback(bool fail)
{
    reset();fail_translation=1;posix_result=fail?-1:0;posix_error=EACCES;
    int result=uam_cache_rename_known_file_retry(expected_from,expected_to);
    assert(result==(fail?-1:0));assert(translate_calls==1 && !native_calls && posix_calls==1);
    assert(errno==(fail?EACCES:EINTR));assert(!unlink_calls && !close_calls);
}
static void assert_routing_fallback(unsigned fail_at,unsigned null_at,bool cross,bool fail)
{
    reset();fail_translation=fail_at;null_filesystem_at=null_at;cross_filesystem=cross;
    posix_result=fail?-1:0;posix_error=ENOSPC;
    int result=uam_cache_rename_known_file_retry(expected_from,expected_to);
    assert(result==(fail?-1:0));assert(!native_calls && posix_calls==1);
    assert(translate_calls==(fail_at==1||null_at==1?1U:2U));
    assert(errno==(fail?ENOSPC:EINTR));assert(!unlink_calls && !close_calls);
}
int main(void)
{
    reset();errno=EDOM;
    assert(!uam_cache_rename_known_file_retry(expected_from,expected_to));
    assert(errno==EDOM && translate_calls==2 && native_calls==1 && !posix_calls);
    assert(!unlink_calls && !close_calls);

    assert_fallback(false);assert_fallback(true);
    assert_routing_fallback(0,0,true,false);
    assert_routing_fallback(0,0,true,true);
    for(unsigned at=1;at<=2;at++) {
        reset();fail_translation=at;
        assert(!uam_cache_rename_known_file_retry(expected_from,expected_to));
        assert(native_calls==0 && posix_calls==1 && errno==EINTR);
        assert(!unlink_calls && !close_calls);
        assert_routing_fallback(at,0,false,false);
        assert_routing_fallback(at,0,false,true);
        assert_routing_fallback(0,at,false,false);
        assert_routing_fallback(0,at,false,true);
    }

    const Result native_errors[]={0x202,0x402,UINT32_MAX};
    for(unsigned i=0;i<sizeof(native_errors)/sizeof(native_errors[0]);i++) {
        reset();native_result=native_errors[i];
        assert(!uam_cache_rename_known_file_retry(expected_from,expected_to));
        assert(translate_calls==2 && native_calls==1 && posix_calls==1 && errno==EINTR);
        assert(!unlink_calls && !close_calls);
        reset();native_result=native_errors[i];posix_result=-1;posix_error=EROFS;
        assert(uam_cache_rename_known_file_retry(expected_from,expected_to)==-1);
        assert(translate_calls==2 && native_calls==1 && posix_calls==1 && errno==EROFS);
        assert(!unlink_calls && !close_calls);
    }
    puts("Native cache rename: same-filesystem fast path, fallback routing, errno and no cleanup side effects PASS");
    return 0;
}
