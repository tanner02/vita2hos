#define _POSIX_C_SOURCE 200809L
#define TEST_THREADED_MUTEX
#include <assert.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <switch.h>
#include "gxm/shader_identity.h"
#include "../../source/gxm_shader_identity.c"
static char flag_path[512],directory[512];
static unsigned logged;
static bool fail_stream,fail_write;
static int opened_fd;
static uint64_t capture_tick(void){return UINT64_C(0x123456789abc);}
static void test_log(const char *format,...) __attribute__((format(printf,1,2)));
static void test_log(const char *format,...)
{(void)format;__atomic_add_fetch(&logged,1,__ATOMIC_SEQ_CST);}
static FILE *capture_fdopen(int fd,const char *mode)
{opened_fd=fd;return fail_stream?NULL:fdopen(fd,mode);}
static size_t capture_fwrite(const void *p,size_t s,size_t n,FILE *f)
{return fail_write?0:fwrite(p,s,n,f);}
#define GXM_INPUT_CAPTURE_FLAG flag_path
#define GXM_INPUT_CAPTURE_DIRECTORY directory
#define GXM_INPUT_CAPTURE_FILES 4U
#define GXM_INPUT_CAPTURE_BYTES 1600U
#define LOG_H
#define LOG test_log
#define fdopen capture_fdopen
#define fwrite capture_fwrite
#define armGetSystemTick capture_tick
#include "../../source/gxm_shader_input_capture.c"
#undef armGetSystemTick
#undef fwrite
#undef fdopen
static unsigned char program[500];
static SceGxmVertexAttribute attrs[2]={{.streamIndex=1,.offset=4,.format=1,.componentCount=4,.regIndex=3},
    {.streamIndex=2,.offset=8,.format=2,.componentCount=2,.regIndex=7}};
static void fixture(unsigned size)
{
    SceGxmProgram header={0};memcpy(&header.magic,"GXP",4);header.size=size;
    memset(program,0x37,sizeof(program));memcpy(program,&header,sizeof(header));
}
static char *call(void)
{
    char *expected=gxm_shader_identity((void *)program,sizeof(program),"vert",attrs,2);
    char *actual=v2h_shader_input_identity((void *)program,sizeof(program),"vert",attrs,2);
    assert(expected && actual && !strcmp(expected,actual));free(expected);return actual;
}
static void file_path(char *path,size_t size,unsigned index)
{assert(snprintf(path,size,"%s/0000123456789abc-%04u.identity",directory,index)>0);}
static void verify_file(unsigned index,const char *expected)
{
    char path[768];file_path(path,sizeof(path),index);FILE *f=fopen(path,"rb");assert(f);
    size_t n=strlen(expected);char *bytes=malloc(n+1);assert(bytes);
    assert(fread(bytes,1,n+1,f)==n && !memcmp(bytes,expected,n) && !fclose(f));free(bytes);
}
static void flag(void)
{FILE *f=fopen(flag_path,"wb");assert(f && fputs("1\n",f)>=0 && !fclose(f));}
static void *concurrent(void *unused)
{(void)unused;free(call());return NULL;}
int main(int argc,char **argv)
{
    assert(sizeof(SceGxmProgram)==156 && SCE_GXM_MAX_VERTEX_ATTRIBUTES==16);
    assert(argc<=2);const char *mode=argc==2?argv[1]:"normal";
    char root[]="/tmp/v2h-shader-input-XXXXXX";assert(mkdtemp(root));
    assert(snprintf(flag_path,sizeof(flag_path),"%s/enabled",root)>0);
    assert(snprintf(directory,sizeof(directory),"%s/captures",root)>0);
    fixture(156);
    if(!strcmp(mode,"disabled")) {
        free(call());flag();free(call());assert(!captures && access(directory,F_OK));
    } else {
        flag();
        /* Invalid original input remains ineligible, with no diagnostic side effects. */
        program[0]=0;assert(!v2h_shader_input_identity((void *)program,sizeof(program),"vert",attrs,2));
        assert(!captures && !atomic_load(&configured));fixture(156);
        if(!strcmp(mode,"bytes")) {
            char *small=call();verify_file(0,small);free(small);
            fixture(500);char *large=call();verify_file(1,large);free(large);
            fixture(156);free(call());assert(captures==2 && bytes==1458);
        } else if(!strcmp(mode,"text")) {
            const char source[]="#version 430\nvoid main(){}\n";
            uint32_t fp[]={0x03000000,0x03000080,0x03000080,0x63000080};
            v2h_shader_text_capture(NULL,source,0,fp,true);assert(!captures);
            char *identity=call();
            v2h_shader_text_capture(identity,source,6,fp,true);assert(captures==1);
            v2h_shader_text_capture(identity,source,4,NULL,true);assert(captures==1);
            v2h_shader_text_capture(identity,source,4,fp,true);assert(captures==2);
            assert(bytes==strlen(identity)+88+strlen(source));
            char path[768];assert(snprintf(path,sizeof(path),"%s/0000123456789abc-0001.glslcap",directory)>0);
            FILE *f=fopen(path,"rb");assert(f);unsigned char raw[256];size_t n=fread(raw,1,sizeof(raw),f);
            assert(n==88+strlen(source) && !fclose(f));
            assert(!memcmp(raw,"V2GXT001",8) && raw[16]==1 && raw[20]==4 && raw[24]==strlen(source));
            assert(!memcmp(raw+28,fp,sizeof(fp)) && raw[44]==1 && !memcmp(raw+88,source,strlen(source)));
            /* Text and identities consume one shared attempt/byte budget. */
            v2h_shader_text_capture(identity,source,4,fp,false);
            v2h_shader_text_capture(identity,source,4,fp,false);
            v2h_shader_text_capture(identity,source,4,fp,false);assert(captures==4);
            free(identity);
        } else if(!strcmp(mode,"collision")) {
            assert(!mkdir(directory,0700));char path[768];file_path(path,sizeof(path),0);
            FILE *f=fopen(path,"wb");assert(f && fputs("sentinel",f)>=0 && !fclose(f));
            char *identity=call();verify_file(0,"sentinel");free(identity);
            identity=call();verify_file(1,identity);free(identity);assert(captures==2);
        } else if(!strcmp(mode,"stream-fail") || !strcmp(mode,"write-fail")) {
            fail_stream=!strcmp(mode,"stream-fail");fail_write=!fail_stream;
            for(unsigned i=0;i<5;++i)free(call());
            assert(captures==4 && logged==4 && fcntl(opened_fd,F_GETFD)==-1 && errno==EBADF);
            for(unsigned i=0;i<4;++i)verify_file(i,"");
        } else if(!strcmp(mode,"concurrent")) {
            pthread_t threads[8];for(unsigned i=0;i<8;++i)assert(!pthread_create(&threads[i],NULL,concurrent,NULL));
            for(unsigned i=0;i<8;++i)assert(!pthread_join(threads[i],NULL));
            char *identity=call();assert(captures==4 && logged==4);
            for(unsigned i=0;i<4;++i)verify_file(i,identity);
            free(identity);
        } else {
            assert(!strcmp(mode,"normal"));char *identity=call();verify_file(0,identity);
            for(unsigned i=0;i<5;++i)free(call());
            assert(captures==4 && logged==4);
            for(unsigned i=0;i<4;++i)verify_file(i,identity);
            free(identity);
        }
    }
    DIR *dir=opendir(directory);
    if(dir) {
        struct dirent *entry;while((entry=readdir(dir))) {
            if(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,".."))continue;
            char path[1024];assert(snprintf(path,sizeof(path),"%s/%s",directory,entry->d_name)>0);assert(!unlink(path));
        }
        assert(!closedir(dir) && !rmdir(directory));
    }
    assert(!unlink(flag_path) && !rmdir(root));puts("Shader input capture: identity preservation, bounded files/bytes and exclusive ownership PASS");
}
