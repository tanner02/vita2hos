#ifndef VITA2HOS_NET_HORIZON_CMSG_H
#define VITA2HOS_NET_HORIZON_CMSG_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* libnx's message serializer copies control bytes without translating them.
 * Horizon's BSD layout has three LE32 header fields but rounds the 12-byte
 * header and every record to eight bytes. ARM32 CMSG_* rounds to four bytes.
 * Keep this wire boundary explicit, independently of native sizeof(long). */
static inline uint32_t v2h_hos_cmsg_u32(const unsigned char *p)
{return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static inline void v2h_hos_cmsg_put_u32(unsigned char *p,uint32_t value)
{for(unsigned i=0;i<4;++i)p[i]=(unsigned char)(value>>(i*8));}
static inline size_t v2h_hos_cmsg_ipv4(void *data,size_t capacity,int level,int type,uint32_t address)
{
    if(!data || capacity<24)return 0;
    unsigned char *bytes=data;memset(bytes,0,24);
    v2h_hos_cmsg_put_u32(bytes,20);v2h_hos_cmsg_put_u32(bytes+4,(uint32_t)level);v2h_hos_cmsg_put_u32(bytes+8,(uint32_t)type);
    memcpy(bytes+16,&address,4);return 24;
}
static inline bool v2h_hos_cmsg_read_ipv4(const void *data,size_t size,int level,int type,uint32_t *address)
{
    if(!data || !address)return false;
    const unsigned char *bytes=data;size_t offset=0;
    while(size-offset>=16) {
        size_t length=v2h_hos_cmsg_u32(bytes+offset);
        if(length<16 || length>size-offset)return false;
        if(v2h_hos_cmsg_u32(bytes+offset+4)==(uint32_t)level && v2h_hos_cmsg_u32(bytes+offset+8)==(uint32_t)type) {
            if(length<20)return false;
            memcpy(address,bytes+offset+16,4);return true;
        }
        if(length>SIZE_MAX-7)return false;
        size_t step=(length+7)&~(size_t)7;if(step>size-offset)return false;
        offset+=step;
    }
    return false;
}
#endif
