/* Independent codec from the supplied packed-format specification. */
#include "net_horizon_message.h"
#include <stdint.h>
#include <limits.h>
#include <string.h>

#define MAX_IOV 16u
#define MAX_PAYLOAD 65507u
typedef struct {void *data;size_t capacity;} Buffer;
typedef struct {Buffer name,control,iov[MAX_IOV];unsigned count;} Plan;
typedef struct {const unsigned char *data;size_t size,at;} Reader;
static int error(int number) {return (int)(UINT32_C(0x80410100)|(unsigned)number);}
static int inspect(const struct msghdr *message,Plan *plan)
{
    if(!message)return error(14);
    uint64_t name=(uint64_t)message->msg_namelen,control=(uint64_t)message->msg_controllen;
    uint64_t count=(uint64_t)message->msg_iovlen;
    if(name>UINT32_MAX || control>UINT32_MAX)return error(84);
    if(count>MAX_IOV)return error(22);
    if((name && !message->msg_name) || (control && !message->msg_control) ||
       (count && !message->msg_iov))return error(14);
    plan->name=(Buffer){message->msg_name,(size_t)name};
    plan->control=(Buffer){message->msg_control,(size_t)control};plan->count=(unsigned)count;
    size_t total=0;
    for(unsigned i=0;i<plan->count;++i) {
        size_t length=message->msg_iov[i].iov_len;
        if(length && !message->msg_iov[i].iov_base)return error(14);
        if(length>MAX_PAYLOAD-total)return error(40);
        total+=length;plan->iov[i]=(Buffer){message->msg_iov[i].iov_base,length};
    }
    return 0;
}
static bool add_size(size_t *total,size_t size)
{if(size>(size_t)INT_MAX-*total)return false;*total+=size;return true;}
static void put_integer(unsigned char *wire,size_t *at,uint64_t value,unsigned bytes)
{for(unsigned i=0;i<bytes;++i)wire[(*at)++]=(unsigned char)(value>>(i*8));}
static void put_buffer(unsigned char *wire,size_t *at,Buffer buffer,bool copying)
{
    if(buffer.capacity) {
        if(copying)memcpy(wire+*at,buffer.data,buffer.capacity);
        else memset(wire+*at,0,buffer.capacity);
    }
    *at+=buffer.capacity;
}
int v2h_hos_message_encode(void *wire,size_t capacity,const struct msghdr *message,bool sending)
{
    if(capacity && !wire)return error(14);
    Plan plan;int result=inspect(message,&plan);if(result)return result;
    size_t needed=21; /* version, name/count/control/flags/msglen integers */
    if(!add_size(&needed,plan.name.capacity) || !add_size(&needed,plan.control.capacity))return error(84);
    for(unsigned i=0;i<plan.count;++i)
        if(!add_size(&needed,8) || !add_size(&needed,plan.iov[i].capacity))return error(84);
    if(needed>capacity)return error(40);
    unsigned char *bytes=wire;size_t at=0;bytes[at++]=8;
    put_integer(bytes,&at,plan.name.capacity,4);put_buffer(bytes,&at,plan.name,sending);
    put_integer(bytes,&at,plan.count,4);
    for(unsigned i=0;i<plan.count;++i) {
        put_integer(bytes,&at,plan.iov[i].capacity,8);put_buffer(bytes,&at,plan.iov[i],sending);
    }
    put_integer(bytes,&at,plan.control.capacity,4);put_buffer(bytes,&at,plan.control,sending);
    put_integer(bytes,&at,(uint32_t)message->msg_flags,4);put_integer(bytes,&at,0,4);
    return (int)at;
}
static bool take(Reader *reader,size_t size,const unsigned char **out)
{
    if(size>reader->size-reader->at)return false;
    *out=reader->data+reader->at;reader->at+=size;return true;
}
static bool integer(Reader *reader,unsigned bytes,uint64_t *value)
{
    const unsigned char *data;if(!take(reader,bytes,&data))return false;
    *value=0;for(unsigned i=0;i<bytes;++i)*value|=(uint64_t)data[i]<<(i*8);
    return true;
}
static int field(Reader *reader,Buffer buffer,unsigned width,const unsigned char **data,size_t *length)
{
    uint64_t value;if(!integer(reader,width,&value))return error(22);
    if(value>buffer.capacity)return error(22);
    *length=(size_t)value;return take(reader,*length,data)?0:error(22);
}
int v2h_hos_message_decode(const void *wire,size_t size,struct msghdr *message,bool receiving)
{
    if(size && !wire)return error(14);
    Plan plan;int result=inspect(message,&plan);if(result)return result;
    Reader reader={wire,size,0};uint64_t version,count,flags,msglen;
    if(!integer(&reader,1,&version) || version!=8)return error(22);
    const unsigned char *name,*control,*parts[MAX_IOV];size_t name_size,control_size,lengths[MAX_IOV],total=0;
    result=field(&reader,plan.name,4,&name,&name_size);if(result)return result;
    if(!integer(&reader,4,&count) || count>plan.count || count>MAX_IOV)return error(22);
    for(unsigned i=0;i<(unsigned)count;++i) {
        result=field(&reader,plan.iov[i],8,&parts[i],&lengths[i]);if(result)return result;
        if(lengths[i]>MAX_PAYLOAD-total)return error(40);
        total+=lengths[i];
    }
    result=field(&reader,plan.control,4,&control,&control_size);if(result)return result;
    if(!integer(&reader,4,&flags) || !integer(&reader,4,&msglen))return error(22);
    if(msglen>INT_MAX)return error(84);
    if(msglen>total && !(flags&(uint32_t)MSG_TRUNC))return error(22);
    /* Original capacities/pointers were copied before parsing; no wire field
     * or early metadata update can enlarge a later destination. */
    if(receiving) {
        if(name_size)memcpy(plan.name.data,name,name_size);
        for(unsigned i=0;i<(unsigned)count;++i)if(lengths[i])memcpy(plan.iov[i].data,parts[i],lengths[i]);
        if(control_size)memcpy(plan.control.data,control,control_size);
    }
    message->msg_namelen=name_size;message->msg_controllen=control_size;
    for(unsigned i=0;i<(unsigned)count;++i)message->msg_iov[i].iov_len=lengths[i];
    message->msg_iovlen=(size_t)count;message->msg_flags=(int)(uint32_t)flags;
    return (int)msglen;
}
