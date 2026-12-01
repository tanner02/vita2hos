#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>
#include "config.h"
#include "log.h"
#include "vita_sha1.h"
#include "gxm/draw_capture.h"
#ifndef GXM_DRAW_CAPTURE_FLAG
#define GXM_DRAW_CAPTURE_FLAG VITA2HOS_ROOT_PATH "/draw-state-capture.enabled"
#endif
#ifndef GXM_DRAW_CAPTURE_DIRECTORY
#define GXM_DRAW_CAPTURE_DIRECTORY VITA2HOS_ROOT_PATH "/draw-state-capture"
#endif
#ifndef GXM_DRAW_CAPTURE_RECORDS
#define GXM_DRAW_CAPTURE_RECORDS 128U
#endif
#ifndef GXM_DRAW_CAPTURE_BYTES
#define GXM_DRAW_CAPTURE_BYTES (32U*1024U*1024U)
#endif
#define PREFIX_LIMIT 65536U
#define TEXTURE_PREFIX_LIMIT (128U*1024U)
static Mutex capture_lock;
static atomic_uint configured;
static uint64_t epoch;
static unsigned attempted;
static size_t charged_bytes;
static unsigned char keys[GXM_DRAW_CAPTURE_RECORDS][GXM_DRAW_CAPTURE_METADATA_SIZE];
typedef struct { unsigned char *data;size_t size,offset;bool okay; } Encoder;
static void put(Encoder *out,const void *data,size_t size)
{
    if(size>out->size-out->offset){out->okay=false;return;}
    memcpy(out->data+out->offset,data,size);out->offset+=size;
}
static void words(Encoder *out,const uint32_t *data,size_t count)
{
    for(size_t i=0;i<count;++i) {
        uint32_t n=data[i];unsigned char bytes[4]={n,n>>8,n>>16,n>>24};put(out,bytes,4);
    }
}
static uint32_t input_prefix_limit(uint32_t kind)
{
    return kind==5?TEXTURE_PREFIX_LIMIT:PREFIX_LIMIT;
}
static bool encode(const GxmDrawCaptureState *s,unsigned char output[GXM_DRAW_CAPTURE_METADATA_SIZE])
{
    Encoder out={output,GXM_DRAW_CAPTURE_METADATA_SIZE,0,true};
#define ARRAY(member) words(&out,s->member,sizeof(s->member)/sizeof(uint32_t))
#define VALUE(member) words(&out,&s->member,1)
    VALUE(context);VALUE(target);VALUE(vertex_program);VALUE(fragment_program);
    put(&out,s->vertex_identity,40);put(&out,s->fragment_identity,40);
    ARRAY(blend);ARRAY(native_blend);ARRAY(native_color);ARRAY(native_color_write);
    ARRAY(native_depth);ARRAY(native_rasterizer);ARRAY(native_sizes);VALUE(blend_enabled);
    ARRAY(viewport);VALUE(viewport_flags);VALUE(width);VALUE(height);
    VALUE(front_disabled);VALUE(back_disabled);VALUE(two_sided);VALUE(used_textures);VALUE(expected_textures);
    for(unsigned i=0;i<32;++i)words(&out,s->textures[i],4);
    for(unsigned i=0;i<32;++i)words(&out,s->texture_layouts[i],10);
    ARRAY(yuv_profiles);VALUE(stream_count);ARRAY(strides);ARRAY(index_sources);
    VALUE(scissor_count);for(unsigned i=0;i<4;++i)words(&out,s->scissors[i],4);
    ARRAY(vertex_layout.bytes);ARRAY(vertex_layout.offsets);VALUE(vertex_layout.size);
    ARRAY(fragment_layout.bytes);ARRAY(fragment_layout.offsets);VALUE(fragment_layout.size);
#undef VALUE
#undef ARRAY
    return out.okay && out.offset==GXM_DRAW_CAPTURE_METADATA_SIZE;
}
bool gxm_draw_capture_active(void)
{
    unsigned state=atomic_load_explicit(&configured,memory_order_acquire);
    if(state)return state==2;
    mutexLock(&capture_lock);state=atomic_load_explicit(&configured,memory_order_relaxed);
    if(!state) {
        FILE *flag=fopen(GXM_DRAW_CAPTURE_FLAG,"rb");state=flag && !fclose(flag)?2:1;
        if(state==2)epoch=armGetSystemTick();
        atomic_store_explicit(&configured,state,memory_order_release);
    }
    mutexUnlock(&capture_lock);return state==2;
}
void gxm_draw_capture_hash_identity(const char *identity,char output[40])
{
    memset(output,0,40);
    if(!identity)return;
    unsigned char hash[20];VitaSha1 sha;vita_sha1_init(&sha);vita_sha1_update(&sha,identity,strlen(identity));
    vita_sha1_finish(&sha,hash);static const char hex[]="0123456789abcdef";
    for(unsigned i=0;i<20;++i){output[i*2]=hex[hash[i]>>4];output[i*2+1]=hex[hash[i]&15];}
}
void gxm_draw_capture_record_inputs(const GxmDrawCaptureState *state,const uint32_t call[5],
    const void *vertex,uint32_t vertex_size,const void *fragment,uint32_t fragment_size,
    const GxmDrawCaptureInput *inputs,unsigned input_count)
{
    if(!state || !call || !gxm_draw_capture_active())return;
    if(input_count>51 || (input_count && !inputs))return;
    size_t input_cost=input_count?24U:0;
    for(unsigned i=0;i<input_count;++i) {
        if(!inputs[i].kind || inputs[i].kind>5 || (inputs[i].size && !inputs[i].data))return;
        uint32_t limit=input_prefix_limit(inputs[i].kind);
        input_cost+=16U+(inputs[i].size>limit?limit:inputs[i].size);
    }
    uint32_t vs=vertex_size>PREFIX_LIMIT?PREFIX_LIMIT:vertex_size;
    uint32_t fs=fragment_size>PREFIX_LIMIT?PREFIX_LIMIT:fragment_size;
    if((vs && !vertex) || (fs && !fragment) || state->vertex_layout.size!=vertex_size ||
       state->fragment_layout.size!=fragment_size)return;
    unsigned char metadata[GXM_DRAW_CAPTURE_METADATA_SIZE];if(!encode(state,metadata))return;
    mutexLock(&capture_lock);
    for(unsigned i=0;i<attempted;++i)if(!memcmp(keys[i],metadata,sizeof(metadata))) {
        mutexUnlock(&capture_lock);return;
    }
    size_t cost=60U+sizeof(metadata)+(size_t)vs+fs+input_cost;
    if(attempted>=GXM_DRAW_CAPTURE_RECORDS || cost>GXM_DRAW_CAPTURE_BYTES-charged_bytes) {
        mutexUnlock(&capture_lock);return;
    }
    unsigned index=attempted++;charged_bytes+=cost;memcpy(keys[index],metadata,sizeof(metadata));
    unsigned char header[60];Encoder out={header,sizeof(header),0,true};put(&out,"V2GXD001",8);
    uint32_t ticks[2]={(uint32_t)epoch,(uint32_t)(epoch>>32)};words(&out,ticks,2);
    uint32_t fields[6]={index,sizeof(metadata),vertex_size,fragment_size,vs,fs};words(&out,fields,6);words(&out,call,5);
    char path[768];int n=snprintf(path,sizeof(path),"%s/%016" PRIx64 "-%04u.draw",GXM_DRAW_CAPTURE_DIRECTORY,epoch,index);
    bool okay=false,draw_created=false,input_created=false;
    if(n>0 && (size_t)n<sizeof(path) && (!mkdir(GXM_DRAW_CAPTURE_DIRECTORY,0700) || errno==EEXIST)) {
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
        if(fd>=0) {
            draw_created=true;
            FILE *file=fdopen(fd,"wb");
            if(file) {
                okay=fwrite(header,1,sizeof(header),file)==sizeof(header) &&
                    fwrite(metadata,1,sizeof(metadata),file)==sizeof(metadata) &&
                    (!vs || fwrite(vertex,1,vs,file)==vs) && (!fs || fwrite(fragment,1,fs,file)==fs);
                if(fclose(file))okay=false;
            } else close(fd);
        }
    }
    if(okay && input_count) {
        n=snprintf(path,sizeof(path),"%s/%016" PRIx64 "-%04u.inputs",GXM_DRAW_CAPTURE_DIRECTORY,epoch,index);
        okay=n>0 && (size_t)n<sizeof(path);
        int fd=okay?open(path,O_WRONLY|O_CREAT|O_EXCL,0600):-1;
        if(fd>=0)input_created=true;
        okay=false;
        if(fd>=0) {
            FILE *file=fdopen(fd,"wb");
            if(file) {
                unsigned char h[24];Encoder e={h,sizeof(h),0,true};put(&e,"V2GXI002",8);
                words(&e,ticks,2);uint32_t fields[]={index,input_count};words(&e,fields,2);
                okay=fwrite(h,1,sizeof(h),file)==sizeof(h);
                for(unsigned i=0;okay && i<input_count;++i) {
                    uint32_t limit=input_prefix_limit(inputs[i].kind);
                    uint32_t stored=(inputs[i].size>limit?limit:inputs[i].size);
                    unsigned char descriptor[16];Encoder d={descriptor,sizeof(descriptor),0,true};
                    uint32_t fields[]={inputs[i].kind,inputs[i].unit,inputs[i].size,stored};words(&d,fields,4);
                    okay=fwrite(descriptor,1,sizeof(descriptor),file)==sizeof(descriptor) &&
                        (!stored || fwrite(inputs[i].data,1,stored,file)==stored);
                }
                if(fclose(file))okay=false;
            } else close(fd);
        }
    }
    if(!okay) {
        if(input_created)unlink(path);
        if(draw_created) {
            n=snprintf(path,sizeof(path),"%s/%016" PRIx64 "-%04u.draw",GXM_DRAW_CAPTURE_DIRECTORY,epoch,index);
            if(n>0 && (size_t)n<sizeof(path))unlink(path);
        }
    }
    mutexUnlock(&capture_lock);
    LOG("GXM_DRAW_STATE_CAPTURE epoch=%016" PRIx64 " index=%u vertex=%08x fragment=%08x saved=%u",
        epoch,index,state->vertex_program,state->fragment_program,(unsigned)okay);
}
void gxm_draw_capture_record(const GxmDrawCaptureState *state,const uint32_t call[5],
    const void *vertex,uint32_t vertex_size,const void *fragment,uint32_t fragment_size)
{
    gxm_draw_capture_record_inputs(state,call,vertex,vertex_size,fragment,fragment_size,NULL,0);
}
