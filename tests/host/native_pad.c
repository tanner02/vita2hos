/* Wire-contract regression for the real single-player configuration helper. */
#include <switch.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t Result;
#define R_FAILED(value) ((value)!=0)
typedef struct { unsigned marker; } Service;
/* Reproduce the SDK's narrow enum storage, independently of wire IDs. */
typedef uint8_t HidNpadIdType;
enum { HidNpadIdType_No1=0,HidNpadIdType_Handheld=32,
       HidNpadStyleSet_NpadStandard=31,SfBufferAttr_HipcPointer=8,SfBufferAttr_In=1 };
typedef struct {
    unsigned buffer_attrs[8];
    struct {const void *ptr;size_t size;} buffers[8];
    bool in_send_pid;
} DispatchParams;
static Service service={0x1234};
static unsigned phase,initializations,dispatches,styles,round_number;
static Result ipc_result,style_result;
static unsigned char snapshots[32][8];
static uint64_t resource_id;
static void hidInitializeNpad(void)
{ assert(!phase);phase=1;++initializations; }
static uint64_t appletGetAppletResourceUserId(void)
{ assert(phase==1);phase=2;return resource_id; }
static Service *hidGetServiceSession(void)
{ assert(phase==2);phase=3;return &service; }
static Result dispatch(Service *session,unsigned command,uint64_t aruid,DispatchParams params)
{
    static const unsigned char expected[8]={0,0,0,0,32,0,0,0};
    assert(phase==3 && session==&service && command==102 && aruid==resource_id);
    assert(params.in_send_pid);
    assert(params.buffer_attrs[0]==(SfBufferAttr_HipcPointer|SfBufferAttr_In));
    assert(params.buffers[0].ptr && params.buffers[0].size==8);
    assert(!memcmp(params.buffers[0].ptr,expected,8));
    for(unsigned i=1;i<8;++i)
        assert(!params.buffer_attrs[i] && !params.buffers[i].ptr && !params.buffers[i].size);
    /* IPC consumes bytes synchronously; retain only owned copies, no pointers. */
    memcpy(snapshots[round_number],params.buffers[0].ptr,8);
    phase=4;++dispatches;return ipc_result;
}
static Result hidSetSupportedNpadStyleSet(unsigned style)
{
    assert(phase==4 && !ipc_result && style==HidNpadStyleSet_NpadStandard);
    phase=5;++styles;return style_result;
}
#define serviceDispatchIn(session,command,input,...) \
    dispatch((session),(command),(input),(DispatchParams){__VA_ARGS__})
#include "native_pad.h"

int main(void)
{
    _Static_assert(sizeof(HidNpadIdType)==1,"model the narrow native enum");
    unsigned expected_styles=0;
    for(round_number=0;round_number<32;++round_number) {
        phase=0;
        resource_id=UINT64_C(0xfedcba9800000000)+round_number;
        ipc_result=round_number%4==1?UINT32_C(0x12345):0;
        style_result=round_number%4==2?UINT32_C(0x23456):0;
        Result expected=ipc_result?ipc_result:style_result;
        assert(native_pad_configure_single_player()==expected);
        if(!ipc_result)++expected_styles;
        assert(initializations==round_number+1 && dispatches==round_number+1);
        assert(styles==expected_styles && phase==(ipc_result?4u:5u));
    }
    for(unsigned i=0;i<32;++i) {
        static const unsigned char expected[8]={0,0,0,0,32,0,0,0};
        assert(!memcmp(snapshots[i],expected,8));
    }
    puts("Native pad IPC wire IDs, ordering and Result propagation checks passed.");
    return 0;
}
