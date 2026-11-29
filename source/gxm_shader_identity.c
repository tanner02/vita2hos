#include <stdlib.h>
#include <string.h>
#include "gxm/shader_identity.h"

static char *hex_bytes(char *out,const void *data,size_t size)
{
    static const char digits[]="0123456789abcdef";
    const unsigned char *bytes=data;
    for(size_t i=0;i<size;++i) {*out++=digits[bytes[i]>>4];*out++=digits[bytes[i]&15];}
    return out;
}
static char *hex_u32(char *out,uint32_t value)
{
    unsigned char bytes[4];for(unsigned i=0;i<4;++i)bytes[i]=(unsigned char)(value>>(8*i));
    return hex_bytes(out,bytes,sizeof(bytes));
}
char *gxm_shader_identity(const SceGxmProgram *program,size_t available,
    const char *name,const SceGxmVertexAttribute *attributes,unsigned count)
{
    if(!program || !name || available<sizeof(*program) ||
        count>SCE_GXM_MAX_VERTEX_ATTRIBUTES || (count && !attributes))return NULL;
    SceGxmProgram header;memcpy(&header,program,sizeof(header));
    if(memcmp(&header.magic,"GXP",4) || header.size<sizeof(header) ||
        header.size>available || header.size>512U*1024U ||
        (uintptr_t)program>UINTPTR_MAX-header.size)return NULL;
    size_t name_size=strnlen(name,65);if(!name_size || name_size>64)return NULL;
    /* Version, GXP size, attribute count, name length, exact name/GXP and
     * canonical little-endian hint fields. All feature switches are fixed by
     * the caller, whose source is included in the generated revision. */
    size_t bytes=9+24+2*(name_size+header.size)+count*16U+1;
    char *identity=malloc(bytes);if(!identity)return NULL;
    memcpy(identity,"V2GXPK01:",9);char *out=identity+9;
    out=hex_u32(out,header.size);out=hex_u32(out,count);out=hex_u32(out,(uint32_t)name_size);
    out=hex_bytes(out,name,name_size);out=hex_bytes(out,program,header.size);
    for(unsigned i=0;i<count;++i) {
        SceGxmVertexAttribute a;memcpy(&a,(const char *)attributes+i*sizeof(a),sizeof(a));
        out=hex_u32(out,(uint32_t)a.streamIndex|((uint32_t)a.offset<<16));
        out=hex_u32(out,(uint32_t)a.format|((uint32_t)a.componentCount<<8)|((uint32_t)a.regIndex<<16));
    }
    *out=0;return identity;
}
