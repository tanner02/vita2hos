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
static unsigned char texture[131073];
static void emit(void){gxm_draw_capture_record(&state,call,vertex,state.vertex_layout.size,fragment,16);}
static void path_for(char *path,size_t size,unsigned index)
{assert(snprintf(path,size,"%s/0000123456789abc-%04u.draw",directory,index)>0);}
static void assert_empty_directory(void)
{
    DIR *dir=opendir(directory);assert(dir);struct dirent *entry;
    while((entry=readdir(dir)))assert(!strcmp(entry->d_name,".") || !strcmp(entry->d_name,".."));
    assert(!closedir(dir));
}
static void flag(void){FILE *f=fopen(flag_path,"wb");assert(f && fputs("1\n",f)>=0 && !fclose(f));}
static void flag_color(const char *identity)
{
    FILE *f=fopen(flag_path,"wb");assert(f && fprintf(f,"color=%.*s\n",40,identity)==47 && !fclose(f));
}
static void flag_color_pair(const char *identity)
{
    FILE *f=fopen(flag_path,"wb");assert(f && fprintf(f,"color-pair=%.*s\n",40,identity)==52 && !fclose(f));
}
static void flag_color_pair_skip(const char *identity,const char *suffix)
{
    FILE *f=fopen(flag_path,"wb");assert(f && fprintf(f,"color-pair=%.*s,%s\n",40,identity,suffix)==53+(int)strlen(suffix) && !fclose(f));
}
static void color_setup(bool matching)
{
    gxm_draw_capture_hash_identity("frag",state.fragment_identity);
    char filter[40];gxm_draw_capture_hash_identity(matching?"frag":"other",filter);
    flag_color(filter);
}
static void color_path(char *path,size_t size,unsigned index)
{assert(snprintf(path,size,"%s/0000123456789abc-%04u.color",directory,index)>0);}
static void after_color_path(char *path,size_t size,unsigned index)
{assert(snprintf(path,size,"%s/0000123456789abc-%04u.after-color",directory,index)>0);}
static void *concurrent(void *unused){(void)unused;emit();return NULL;}
int main(int argc,char **argv)
{
    assert(argc<=2);const char *mode=argc==2?argv[1]:"normal";
    char root[]="/tmp/v2h-draw-state-XXXXXX";assert(mkdtemp(root));
    assert(snprintf(flag_path,sizeof(flag_path),"%s/enabled",root)>0);
    assert(snprintf(directory,sizeof(directory),"%s/records",root)>0);
    memset(vertex,0x31,sizeof(vertex));memset(fragment,0x72,sizeof(fragment));
    memset(texture,0x55,sizeof(texture));
    state.context=0x1234;state.width=64;state.height=32;
    state.vertex_layout.size=state.vertex_layout.bytes[0]=16;
    state.fragment_layout.size=state.fragment_layout.bytes[0]=16;
    gxm_draw_capture_hash_identity("abc",state.vertex_identity);
    assert(!memcmp(state.vertex_identity,"a9993e364706816aba3e25717850c26c9cd0d89d",40));
    GxmDrawCaptureState before=state;
    if(!strcmp(mode,"disabled")){emit();flag();emit();assert(!attempted && access(directory,F_OK));}
    else {
        bool color_mode=!strncmp(mode,"color-",6) || !strncmp(mode,"pair-",5);
        if(!strncmp(mode,"pair-",5)) {
            gxm_draw_capture_hash_identity("frag",state.fragment_identity);
            char filter[40];gxm_draw_capture_hash_identity("frag",filter);
            if(!strcmp(mode,"pair-skip"))flag_color_pair_skip(filter,"skip=1");
            else if(!strcmp(mode,"pair-invalid"))flag_color_pair_skip(filter,"skip=128");
            else flag_color_pair(filter);
        } else if(color_mode)color_setup(strcmp(mode,"color-nonmatch")!=0);else flag();
        gxm_draw_capture_record(&state,call,NULL,16,fragment,16);assert(!attempted);
        if(!strcmp(mode,"bytes")) {
            state.vertex_layout.size=state.vertex_layout.bytes[0]=sizeof(vertex);
            for(unsigned i=0;i<3;++i){state.context=i+1;emit();}
            assert(attempted==2); /* Byte budget reached before record-count cap. */
        } else if(!strcmp(mode,"inputs")) {
            GxmDrawCaptureInput inputs[]={{1,3,sizeof(vertex),vertex},{2,0,16,fragment},{5,15,87408,texture}};
            gxm_draw_capture_record_inputs(&state,call,vertex,16,fragment,16,NULL,1);assert(!attempted);
            inputs[0].data=NULL;
            gxm_draw_capture_record_inputs(&state,call,vertex,16,fragment,16,inputs,2);assert(!attempted);
            inputs[0].data=vertex;
            gxm_draw_capture_record_inputs(&state,call,vertex,16,fragment,16,inputs,3);
            assert(attempted==1 && charged_bytes==60+GXM_DRAW_CAPTURE_METADATA_SIZE+32+24+48+65536+16+87408);
            memset(vertex,0xff,sizeof(vertex));
            char path[768];assert(snprintf(path,sizeof(path),"%s/0000123456789abc-0000.inputs",directory)>0);
            FILE *f=fopen(path,"rb");assert(f);unsigned char h[40];
            assert(fread(h,1,sizeof(h),f)==sizeof(h) && !memcmp(h,"V2GXI002",8));
            assert(h[20]==3 && h[24]==1 && h[28]==3);
            assert(h[32]==0x70 && h[33]==0x11 && h[34]==1); /* full 70000 */
            assert(h[36]==0 && h[37]==0 && h[38]==1); /* stored 65536 */
            for(unsigned i=0;i<65536;++i)assert(fgetc(f)==0x31);
            assert(fread(h,1,16,f)==16 && h[0]==2 && h[8]==16 && h[12]==16);
            for(unsigned i=0;i<16;++i)assert(fgetc(f)==0x72);
            assert(fread(h,1,16,f)==16 && h[0]==5 && h[4]==15 && h[8]==0x70 && h[9]==0x55 && h[10]==1 && h[12]==0x70 && h[13]==0x55 && h[14]==1);
            for(unsigned i=0;i<87408;++i)assert(fgetc(f)==0x55);
            assert(fgetc(f)==EOF && !fclose(f));
            state.context++;
            gxm_draw_capture_record_inputs(&state,call,vertex,16,fragment,16,inputs,3);
            assert(attempted==1 && charged_bytes==60+GXM_DRAW_CAPTURE_METADATA_SIZE+32+24+48+65536+16+87408);
        } else if(!strncmp(mode,"color-bad-",10)) {
            GxmDrawCaptureColor ticket={0};uint32_t pitch=256,format=1,gamma=0,scratch=8192;
            GxmDrawCaptureInput input={2,0,16,fragment};
            if(!strcmp(mode,"color-bad-width"))state.width=0;
            else if(!strcmp(mode,"color-bad-pitch"))pitch=255;
            else if(!strcmp(mode,"color-bad-format"))format=2;
            else if(!strcmp(mode,"color-bad-gamma"))gamma=2;
            else if(!strcmp(mode,"color-bad-overflow")){state.height=2;pitch=UINT32_MAX&~63U;scratch=UINT32_MAX;}
            else if(!strcmp(mode,"color-bad-scratch"))scratch=1;
            else assert(0);
            assert(gxm_draw_capture_active());
            assert(!gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,
                pitch,format,gamma,scratch,&ticket));
            assert(!ticket.epoch && attempted==1 && charged_bytes==60+GXM_DRAW_CAPTURE_METADATA_SIZE+32+24+32);
        } else if(!strcmp(mode,"color-nonmatch") || !strcmp(mode,"color-quota")) {
            GxmDrawCaptureColor ticket={0};GxmDrawCaptureInput input={2,0,16,fragment};
            uint32_t base=60+GXM_DRAW_CAPTURE_METADATA_SIZE+32+24+32;
            if(!strcmp(mode,"color-quota"))charged_bytes=GXM_DRAW_CAPTURE_BYTES-base-1;
            assert(gxm_draw_capture_active());
            assert(!gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,
                256,1,0,8192,&ticket));
            assert(!ticket.epoch && attempted==1 && charged_bytes==
                (!strcmp(mode,"color-quota")?GXM_DRAW_CAPTURE_BYTES-1:base));
            char path[768];color_path(path,sizeof(path),0);assert(access(path,F_OK)==-1);
        } else if(!strcmp(mode,"color-match")) {
            assert(gxm_draw_capture_active());
            GxmDrawCaptureColor ticket;memset(&ticket,0xa5,sizeof(ticket));
            GxmDrawCaptureInput input={2,0,16,fragment};
            const uint32_t base=60+GXM_DRAW_CAPTURE_METADATA_SIZE+32+24+32,color_bytes=256*32;
            assert(gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,
                256,1,0,color_bytes,&ticket));
            assert(ticket.epoch==epoch && ticket.index==0 && ticket.width==64 && ticket.height==32 &&
                   ticket.pitch==256 && ticket.format==1 && ticket.gamma==0 && ticket.bytes==color_bytes && ticket.phases==1);
            assert(charged_bytes==base+48+color_bytes+color_bytes);
            char path[768];color_path(path,sizeof(path),0);assert(access(path,F_OK)==-1);
            assert(!gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,
                256,1,0,color_bytes,&(GxmDrawCaptureColor){0}));
            assert(charged_bytes==base+48+color_bytes+color_bytes);
            GxmDrawCaptureColor bad=ticket;
            bad.width=0;assert(!gxm_draw_capture_color_write(&bad,texture,sizeof(texture)));
            bad=ticket;bad.pitch=UINT32_MAX&~63U;assert(!gxm_draw_capture_color_write(&bad,texture,sizeof(texture)));
            bad=ticket;bad.format=2;assert(!gxm_draw_capture_color_write(&bad,texture,sizeof(texture)));
            bad=ticket;bad.gamma=2;assert(!gxm_draw_capture_color_write(&bad,texture,sizeof(texture)));
            bad=ticket;bad.bytes=UINT32_MAX;assert(!gxm_draw_capture_color_write(&bad,texture,sizeof(texture)));
            assert(!gxm_draw_capture_color_write(&ticket,texture,color_bytes-1));
            assert(!gxm_draw_capture_color_after_write(&ticket,texture,color_bytes));
            GxmDrawCaptureColor forged=ticket;forged.phases=3;
            assert(!gxm_draw_capture_color_write(&forged,texture,color_bytes));
            assert(gxm_draw_capture_color_write(&ticket,texture,color_bytes));
            FILE *f=fopen(path,"rb");assert(f);unsigned char header[48];
            assert(fread(header,1,sizeof(header),f)==sizeof(header) && !memcmp(header,"V2GXC001",8));
            assert(header[8]==0xbc && header[9]==0x9a && header[10]==0x78 && header[11]==0x56);
            assert(header[16]==0 && header[20]==64 && header[24]==32 && header[28]==0 && header[29]==1);
            assert(header[32]==1 && header[36]==0 && header[40]==0 && header[44]==0);
            for(unsigned i=0;i<color_bytes;++i)assert(fgetc(f)==0x55);
            assert(fgetc(f)==EOF && !fclose(f));
            assert(!gxm_draw_capture_color_write(&ticket,texture,color_bytes));
            state.context++;
            GxmDrawCaptureColor ordinary={0};gxm_draw_capture_record(&state,call,vertex,16,fragment,16);
            ordinary=(GxmDrawCaptureColor){ticket.epoch,1,ticket.width,ticket.height,ticket.pitch,ticket.format,ticket.gamma,ticket.bytes,1};
            assert(!gxm_draw_capture_color_write(&ordinary,texture,color_bytes));
            state.context++;
            GxmDrawCaptureColor failed={0};
            assert(gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,
                256,1,0,color_bytes,&failed));
            fail_write=true;color_path(path,sizeof(path),failed.index);
            assert(!gxm_draw_capture_color_write(&failed,texture,color_bytes));fail_write=false;
            assert(access(path,F_OK)==-1);
        } else if(!strcmp(mode,"pair-success") || !strcmp(mode,"pair-collision") || !strcmp(mode,"pair-post-fail") || !strcmp(mode,"pair-quota") ||
                  !strcmp(mode,"pair-skip") || !strcmp(mode,"pair-invalid")) {
            GxmDrawCaptureColor ticket={0};GxmDrawCaptureInput input={2,0,16,fragment};
            uint32_t base=60+GXM_DRAW_CAPTURE_METADATA_SIZE+32+24+32,color_bytes=256*32;
            if(!strcmp(mode,"pair-skip")) {
                assert(!gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,256,1,0,color_bytes,&ticket));
                assert(attempted==1 && charged_bytes==base);
                assert(!gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,256,1,0,color_bytes,&ticket));
                state.context++;
                assert(gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,256,1,0,color_bytes,&ticket));
                assert(ticket.phases==3 && attempted==2);
            } else if(!strcmp(mode,"pair-invalid")) {
                assert(!gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,256,1,0,color_bytes,&ticket));
                assert(attempted==1 && charged_bytes==base);
            } else {
            if(!strcmp(mode,"pair-quota"))charged_bytes=GXM_DRAW_CAPTURE_BYTES-base-(48+color_bytes+color_bytes);
            assert(gxm_draw_capture_active());
            assert(gxm_draw_capture_record_inputs_color(&state,call,vertex,16,fragment,16,&input,1,256,1,0,color_bytes,&ticket)==(!strcmp(mode,"pair-success") || !strcmp(mode,"pair-collision") || !strcmp(mode,"pair-post-fail")));
            if(!strcmp(mode,"pair-quota"))assert(!ticket.epoch && charged_bytes==GXM_DRAW_CAPTURE_BYTES-(48+color_bytes+color_bytes));
            else {
                assert(ticket.phases==3 && charged_bytes==base+2*(48+color_bytes+color_bytes));
                char path[768],after[768];color_path(path,sizeof(path),0);after_color_path(after,sizeof(after),0);
                if(!strcmp(mode,"pair-collision")) {
                    FILE *sentinel=fopen(after,"wb");assert(sentinel && fputs("sentinel",sentinel)>=0 && !fclose(sentinel));
                }
                assert(gxm_draw_capture_color_write(&ticket,texture,color_bytes));
                GxmDrawCaptureColor forged=ticket;forged.phases=1;
                assert(!gxm_draw_capture_color_write(&forged,texture,color_bytes));
                if(!strcmp(mode,"pair-success"))assert(!gxm_draw_capture_color_after_write(&ticket,texture,color_bytes-1));
                if(!strcmp(mode,"pair-post-fail")) {
                    fail_write=true;assert(!gxm_draw_capture_color_after_write(&ticket,texture,color_bytes));fail_write=false;
                    assert(access(after,F_OK)==-1);
                }
                if(strcmp(mode,"pair-post-fail"))
                    assert(gxm_draw_capture_color_after_write(&ticket,texture,color_bytes)==!strcmp(mode,"pair-success"));
                FILE *f=fopen(path,"rb");assert(f);unsigned char h[48];
                assert(fread(h,1,48,f)==48 && !memcmp(h,"V2GXC001",8) && h[44]==0 && !fclose(f));
                if(!strcmp(mode,"pair-post-fail"))assert(access(after,F_OK)==-1);
                else {
                    f=fopen(after,"rb");assert(f);
                    if(!strcmp(mode,"pair-collision")) {char text[9]={0};assert(fread(text,1,8,f)==8 && !strcmp(text,"sentinel"));}
                    else assert(fread(h,1,48,f)==48 && !memcmp(h,"V2GXA001",8) && h[44]==0);
                    assert(!fclose(f));
                }
                assert(!gxm_draw_capture_color_write(&ticket,texture,color_bytes-1));
            }
            }
        } else if(!strcmp(mode,"texture-cap")) {
            memset(texture,0x55,sizeof(texture));
            GxmDrawCaptureInput input={5,4,sizeof(texture),texture};
            gxm_draw_capture_record_inputs(&state,call,vertex,16,fragment,16,&input,1);
            assert(attempted==1 && charged_bytes==60+GXM_DRAW_CAPTURE_METADATA_SIZE+32+24+16+131072);
            char path[768];assert(snprintf(path,sizeof(path),"%s/0000123456789abc-0000.inputs",directory)>0);
            FILE *f=fopen(path,"rb");assert(f);unsigned char h[40];
            assert(fread(h,1,40,f)==40 && !memcmp(h,"V2GXI002",8));
            assert(h[24]==5 && h[28]==4 && h[32]==1 && h[33]==0 && h[34]==2 && h[35]==0);
            assert(h[36]==0 && h[37]==0 && h[38]==2 && h[39]==0);
            for(unsigned i=0;i<131072;++i)assert(fgetc(f)==0x55);
            assert(fgetc(f)==EOF && !fclose(f));
        } else if(!strcmp(mode,"collision")) {
            assert(!mkdir(directory,0700));char path[768];path_for(path,sizeof(path),0);
            FILE *f=fopen(path,"wb");assert(f && fputs("sentinel",f)>=0 && !fclose(f));emit();
            char text[9]={0};f=fopen(path,"rb");assert(f && fread(text,1,8,f)==8 && !strcmp(text,"sentinel") && !fclose(f));
            state.context++;emit();assert(attempted==2);
        } else if(!strcmp(mode,"input-collision")) {
            assert(!mkdir(directory,0700));
            char path[768];assert(snprintf(path,sizeof(path),"%s/0000123456789abc-0000.inputs",directory)>0);
            FILE *f=fopen(path,"wb");assert(f && fputs("sentinel",f)>=0 && !fclose(f));
            GxmDrawCaptureInput input={5,4,16,fragment};
            gxm_draw_capture_record_inputs(&state,call,vertex,16,fragment,16,&input,1);
            path_for(path,sizeof(path),0);assert(access(path,F_OK)==-1);
            assert(snprintf(path,sizeof(path),"%s/0000123456789abc-0000.inputs",directory)>0);
            char text[9]={0};f=fopen(path,"rb");assert(f && fread(text,1,8,f)==8 && !strcmp(text,"sentinel") && !fclose(f));
            assert(attempted==1 && logged==1);
        } else if(!strcmp(mode,"stream-fail") || !strcmp(mode,"write-fail")) {
            fail_stream=!strcmp(mode,"stream-fail");fail_write=!fail_stream;
            for(unsigned i=0;i<4;++i){state.context=i;emit();}
            assert(attempted==3 && logged==3 && fcntl(opened_fd,F_GETFD)==-1 && errno==EBADF);
            assert_empty_directory();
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
