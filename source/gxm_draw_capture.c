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
static bool has_color_filter;
static uint32_t color_filter_phases;
static unsigned configured_skip,skipped_matching;
static char color_filter[40];
static bool color_ticket_issued[GXM_DRAW_CAPTURE_RECORDS];
static GxmDrawCaptureColor reserved_color_tickets[GXM_DRAW_CAPTURE_RECORDS];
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
static bool parse_color_filter(const unsigned char *text,size_t size)
{
    if(size && text[size-1]=='\n')size--;
    size_t prefix;
    if(size==46 && !memcmp(text,"color=",6)) { prefix=6;color_filter_phases=1; }
    else if(size==51 && !memcmp(text,"color-pair=",11)) { prefix=11;color_filter_phases=3;configured_skip=0; }
    else if(size>=58 && size<=61 && !memcmp(text,"color-pair=",11) &&
            !memcmp(text+51,",skip=",6)) {
        prefix=11;color_filter_phases=3;configured_skip=0;
        for(size_t i=57;i<size;++i) {
            if(text[i]<'0' || text[i]>'9' || configured_skip>12U)return false;
            configured_skip=configured_skip*10U+(unsigned)(text[i]-'0');
        }
        if(configured_skip>127)return false;
    }
    else return false;
    for(unsigned i=0;i<40;++i) {
        unsigned char c=text[prefix+i];
        if(!((c>='0' && c<='9') || (c>='a' && c<='f')))return false;
        color_filter[i]=(char)c;
    }
    return true;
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
        FILE *flag=fopen(GXM_DRAW_CAPTURE_FLAG,"rb");state=1;
        if(flag) {
            unsigned char content[64];size_t size=fread(content,1,sizeof(content),flag);
            bool okay=!ferror(flag);
            if(fclose(flag))okay=false;
            if(okay) {state=2;has_color_filter=parse_color_filter(content,size);}
        }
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
static bool record_inputs(const GxmDrawCaptureState *state,const uint32_t call[5],
    const void *vertex,uint32_t vertex_size,const void *fragment,uint32_t fragment_size,
    const GxmDrawCaptureInput *inputs,unsigned input_count,bool request_color,
    uint32_t pitch,uint32_t format,uint32_t gamma,uint32_t scratch_bytes,
    GxmDrawCaptureColor *ticket)
{
    if(ticket)memset(ticket,0,sizeof(*ticket));
    if(!state || !call || !gxm_draw_capture_active())return false;
    if(input_count>51 || (input_count && !inputs))return false;
    size_t input_cost=input_count?24U:0;
    for(unsigned i=0;i<input_count;++i) {
        if(!inputs[i].kind || inputs[i].kind>5 || (inputs[i].size && !inputs[i].data))return false;
        uint32_t limit=input_prefix_limit(inputs[i].kind);
        input_cost+=16U+(inputs[i].size>limit?limit:inputs[i].size);
    }
    uint32_t vs=vertex_size>PREFIX_LIMIT?PREFIX_LIMIT:vertex_size;
    uint32_t fs=fragment_size>PREFIX_LIMIT?PREFIX_LIMIT:fragment_size;
    if((vs && !vertex) || (fs && !fragment) || state->vertex_layout.size!=vertex_size ||
       state->fragment_layout.size!=fragment_size)return false;
    unsigned char metadata[GXM_DRAW_CAPTURE_METADATA_SIZE];if(!encode(state,metadata))return false;
    uint64_t color_bytes=(uint64_t)pitch*state->height;
    bool color_valid=request_color && input_count>0 && state->width && state->height && state->width<=4096 &&
        state->height<=4096 && pitch>=state->width*4U && !(pitch&63U) && format==1 && gamma<=1 &&
        color_bytes<=GXM_DRAW_CAPTURE_BYTES && color_bytes<=UINT32_MAX && scratch_bytes>=color_bytes &&
        scratch_bytes<=GXM_DRAW_CAPTURE_BYTES;
    bool color_match=color_valid && has_color_filter &&
        !memcmp(state->fragment_identity,color_filter,sizeof(color_filter));
    mutexLock(&capture_lock);
    for(unsigned i=0;i<attempted;++i)if(!memcmp(keys[i],metadata,sizeof(metadata))) {
        mutexUnlock(&capture_lock);return false;
    }
    uint64_t cost=60U+sizeof(metadata)+(uint64_t)vs+fs+input_cost;
    uint32_t phases=color_match?color_filter_phases:0;
    uint64_t color_extra=color_match?(uint64_t)(phases==3?2U:1U)*(48U+color_bytes+scratch_bytes):0;
    bool skip_color=color_match && skipped_matching<configured_skip;
    bool reserve_color=color_match && !skip_color && charged_bytes<=GXM_DRAW_CAPTURE_BYTES &&
        color_extra<=GXM_DRAW_CAPTURE_BYTES-charged_bytes &&
        cost<=GXM_DRAW_CAPTURE_BYTES-charged_bytes-color_extra;
    if(attempted>=GXM_DRAW_CAPTURE_RECORDS || cost>GXM_DRAW_CAPTURE_BYTES-charged_bytes) {
        mutexUnlock(&capture_lock);return false;
    }
    unsigned index=attempted++;
    if(skip_color)++skipped_matching;
    charged_bytes+=(size_t)(cost+(reserve_color && !skip_color?color_extra:0));memcpy(keys[index],metadata,sizeof(metadata));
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
    GxmDrawCaptureColor issued={0};
    if(okay && reserve_color && ticket) {
        issued=(GxmDrawCaptureColor){epoch,index,state->width,state->height,pitch,format,gamma,(uint32_t)color_bytes,phases};
        reserved_color_tickets[index]=issued;color_ticket_issued[index]=true;
    }
    mutexUnlock(&capture_lock);
    LOG("GXM_DRAW_STATE_CAPTURE epoch=%016" PRIx64 " index=%u vertex=%08x fragment=%08x saved=%u",
        epoch,index,state->vertex_program,state->fragment_program,(unsigned)okay);
    if(okay && reserve_color && ticket) {
        *ticket=issued;
        return true;
    }
    return false;
}
void gxm_draw_capture_record_inputs(const GxmDrawCaptureState *state,const uint32_t call[5],
    const void *vertex,uint32_t vertex_size,const void *fragment,uint32_t fragment_size,
    const GxmDrawCaptureInput *inputs,unsigned input_count)
{
    (void)record_inputs(state,call,vertex,vertex_size,fragment,fragment_size,inputs,input_count,
                        false,0,0,0,0,NULL);
}
bool gxm_draw_capture_record_inputs_color(const GxmDrawCaptureState *state,const uint32_t call[5],
    const void *vertex,uint32_t vertex_size,const void *fragment,uint32_t fragment_size,
    const GxmDrawCaptureInput *inputs,unsigned input_count,uint32_t pitch,uint32_t format,
    uint32_t gamma,uint32_t scratch_bytes,GxmDrawCaptureColor *out)
{
    if(!out) {
        (void)record_inputs(state,call,vertex,vertex_size,fragment,fragment_size,inputs,input_count,
                            false,0,0,0,0,NULL);
        return false;
    }
    return record_inputs(state,call,vertex,vertex_size,fragment,fragment_size,inputs,input_count,
                         true,pitch,format,gamma,scratch_bytes,out);
}
static bool color_write(const GxmDrawCaptureColor *,const void *,uint32_t,bool);
bool gxm_draw_capture_color_write(const GxmDrawCaptureColor *ticket,const void *bytes,
                                  uint32_t available)
{
    return color_write(ticket,bytes,available,false);
}
bool gxm_draw_capture_color_after_write(const GxmDrawCaptureColor *ticket,const void *bytes,
                                        uint32_t available)
{
    return color_write(ticket,bytes,available,true);
}
static bool color_write(const GxmDrawCaptureColor *ticket,const void *bytes,
                        uint32_t available,bool after)
{
    if(!ticket || !bytes || !ticket->width || !ticket->height || ticket->width>4096 ||
       ticket->height>4096 || ticket->pitch<ticket->width*4U || (ticket->pitch&63U) ||
       ticket->format!=1 || ticket->gamma>1 || ticket->bytes>GXM_DRAW_CAPTURE_BYTES ||
       (uint64_t)ticket->pitch*ticket->height!=ticket->bytes || available<ticket->bytes)
        return false;
    if(ticket->phases!=1 && ticket->phases!=3)return false;
    if(after && ticket->phases!=3)return false;
    mutexLock(&capture_lock);
    if(ticket->epoch!=epoch || ticket->index>=attempted ||
       ticket->index>=GXM_DRAW_CAPTURE_RECORDS || !color_ticket_issued[ticket->index]) {
        mutexUnlock(&capture_lock);return false;
    }
    const GxmDrawCaptureColor *reserved=&reserved_color_tickets[ticket->index];
    if(ticket->epoch!=reserved->epoch || ticket->index!=reserved->index ||
       ticket->width!=reserved->width || ticket->height!=reserved->height ||
       ticket->pitch!=reserved->pitch || ticket->format!=reserved->format ||
       ticket->gamma!=reserved->gamma || ticket->bytes!=reserved->bytes ||
       ticket->phases!=reserved->phases) {
        mutexUnlock(&capture_lock);return false;
    }
    char path[768];int n=snprintf(path,sizeof(path),"%s/%016" PRIx64 "-%04u%s",
        GXM_DRAW_CAPTURE_DIRECTORY,ticket->epoch,ticket->index,after?".after-color":".color");
    bool created=false,okay=false;
    if(n>0 && (size_t)n<sizeof(path)) {
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
        if(fd>=0) {
            created=true;
            FILE *file=fdopen(fd,"wb");
            if(file) {
                unsigned char header[48];Encoder out={header,sizeof(header),0,true};
                put(&out,after?"V2GXA001":"V2GXC001",8);
                uint32_t ticks[2]={(uint32_t)ticket->epoch,(uint32_t)(ticket->epoch>>32)};
                words(&out,ticks,2);
                uint32_t fields[]={ticket->index,ticket->width,ticket->height,ticket->pitch,
                                   ticket->format,ticket->gamma,ticket->bytes,0};
                words(&out,fields,8);
                okay=out.okay && out.offset==sizeof(header) &&
                    fwrite(header,1,sizeof(header),file)==sizeof(header) &&
                    (!ticket->bytes || fwrite(bytes,1,ticket->bytes,file)==ticket->bytes);
                if(fclose(file))okay=false;
            } else close(fd);
        }
    }
    if(created && !okay)unlink(path);
    mutexUnlock(&capture_lock);
    return okay;
}
void gxm_draw_capture_record(const GxmDrawCaptureState *state,const uint32_t call[5],
    const void *vertex,uint32_t vertex_size,const void *fragment,uint32_t fragment_size)
{
    gxm_draw_capture_record_inputs(state,call,vertex,vertex_size,fragment,fragment_size,NULL,0);
}
