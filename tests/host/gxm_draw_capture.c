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
#include "gxm/draw_capture.h"
static char flag_path[512],directory[512];
static bool fail_stream,fail_write;
static int opened_fd;
static unsigned logged;
static uint64_t capture_tick(void){return UINT64_C(0x123456789abc);}
static void test_log(const char *format,...) __attribute__((format(printf,1,2)));
static void test_log(const char *format,...){(void)format;__atomic_add_fetch(&logged,1,__ATOMIC_SEQ_CST);}
static FILE *capture_fdopen(int fd,const char *mode){opened_fd=fd;return fail_stream?NULL:fdopen(fd,mode);}
static size_t capture_fwrite(const void *p,size_t s,size_t n,FILE *f){return fail_write?0:fwrite(p,s,n,f);}
#define GXM_DRAW_CAPTURE_FLAG flag_path
#define GXM_DRAW_CAPTURE_DIRECTORY directory
#define GXM_DRAW_CAPTURE_RECORDS 3U
#define GXM_DRAW_CAPTURE_BYTES 180000U
#define LOG_H
#define LOG test_log
#define fdopen capture_fdopen
#define fwrite capture_fwrite
#define armGetSystemTick capture_tick
#include "../../source/gxm_draw_capture.c"
#undef armGetSystemTick
#undef fwrite
#undef fdopen
static GxmDrawCaptureState state;
static const uint32_t call[5]={4,0,6,1,0x42};
static unsigned char vertex[70000],fragment[16];
static void emit(void){gxm_draw_capture_record(&state,call,vertex,state.vertex_layout.size,fragment,16);}
static void path_for(char *path,size_t size,unsigned index)
{assert(snprintf(path,size,"%s/0000123456789abc-%04u.draw",directory,index)>0);}
static void flag(void){FILE *f=fopen(flag_path,"wb");assert(f && fputs("1\n",f)>=0 && !fclose(f));}
static void *concurrent(void *unused){(void)unused;emit();return NULL;}
int main(int argc,char **argv)
{
    assert(argc<=2);const char *mode=argc==2?argv[1]:"normal";
    char root[]="/tmp/v2h-draw-state-XXXXXX";assert(mkdtemp(root));
    assert(snprintf(flag_path,sizeof(flag_path),"%s/enabled",root)>0);
    assert(snprintf(directory,sizeof(directory),"%s/records",root)>0);
    memset(vertex,0x31,sizeof(vertex));memset(fragment,0x72,sizeof(fragment));
    state.context=0x1234;state.width=64;state.height=32;
    state.vertex_layout.size=state.vertex_layout.bytes[0]=16;
    state.fragment_layout.size=state.fragment_layout.bytes[0]=16;
    gxm_draw_capture_hash_identity("abc",state.vertex_identity);
    assert(!memcmp(state.vertex_identity,"a9993e364706816aba3e25717850c26c9cd0d89d",40));
    GxmDrawCaptureState before=state;
    if(!strcmp(mode,"disabled")){emit();flag();emit();assert(!attempted && access(directory,F_OK));}
    else {
        flag();
        gxm_draw_capture_record(&state,call,NULL,16,fragment,16);assert(!attempted);
        if(!strcmp(mode,"bytes")) {
            state.vertex_layout.size=state.vertex_layout.bytes[0]=sizeof(vertex);
            for(unsigned i=0;i<3;++i){state.context=i+1;emit();}
            assert(attempted==2); /* Byte budget reached before record-count cap. */
        } else if(!strcmp(mode,"collision")) {
            assert(!mkdir(directory,0700));char path[768];path_for(path,sizeof(path),0);
            FILE *f=fopen(path,"wb");assert(f && fputs("sentinel",f)>=0 && !fclose(f));emit();
            char text[9]={0};f=fopen(path,"rb");assert(f && fread(text,1,8,f)==8 && !strcmp(text,"sentinel") && !fclose(f));
            state.context++;emit();assert(attempted==2);
        } else if(!strcmp(mode,"stream-fail") || !strcmp(mode,"write-fail")) {
            fail_stream=!strcmp(mode,"stream-fail");fail_write=!fail_stream;
            for(unsigned i=0;i<4;++i){state.context=i;emit();}
            assert(attempted==3 && logged==3 && fcntl(opened_fd,F_GETFD)==-1 && errno==EBADF);
        } else if(!strcmp(mode,"concurrent")) {
            pthread_t threads[8];for(unsigned i=0;i<8;++i)assert(!pthread_create(&threads[i],NULL,concurrent,NULL));
            for(unsigned i=0;i<8;++i)assert(!pthread_join(threads[i],NULL));
            assert(attempted==1 && logged==1 && !memcmp(&state,&before,sizeof(state)));
        } else {
            assert(!strcmp(mode,"normal"));emit();memset(vertex,0xff,16);emit();
            assert(attempted==1 && !memcmp(&state,&before,sizeof(state)));
            char path[768];path_for(path,sizeof(path),0);FILE *f=fopen(path,"rb");assert(f);
            unsigned char bytes[60+GXM_DRAW_CAPTURE_METADATA_SIZE+32];assert(fread(bytes,1,sizeof(bytes),f)==sizeof(bytes) && fgetc(f)==EOF && !fclose(f));
            assert(!memcmp(bytes,"V2GXD001",8) && bytes[60]==0x34 && bytes[61]==0x12);
            for(unsigned i=0;i<16;++i)assert(bytes[60+GXM_DRAW_CAPTURE_METADATA_SIZE+i]==0x31);
            const char *export=getenv("GXM_DRAW_CAPTURE_TEST_OUTPUT");
            if(export){f=fopen(export,"wb");assert(f && fwrite(bytes,1,sizeof(bytes),f)==sizeof(bytes) && !fclose(f));}
            for(unsigned i=1;i<4;++i){state.context=i;emit();}assert(attempted==3 && logged==3);
        }
    }
    DIR *dir=opendir(directory);
    if(dir){struct dirent *e;while((e=readdir(dir))){if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
        char path[1024];assert(snprintf(path,sizeof(path),"%s/%s",directory,e->d_name)>0);assert(!unlink(path));}
        assert(!closedir(dir) && !rmdir(directory));}
    assert(!unlink(flag_path) && !rmdir(root));puts("Draw capture: immutable bytes, dedup, quotas and exclusive files PASS");
}
