#ifndef VITA2HOS_NATIVE_PAD_H
#define VITA2HOS_NATIVE_PAD_H
#include <switch.h>

/* libnx's enum array is one byte per ID with this ARM32 toolchain. HID's
 * supported-ID IPC buffer contains 32-bit IDs, independently of the C enum. */
static inline Result native_pad_configure_single_player(void)
{
    const uint32_t ids[]={HidNpadIdType_No1,HidNpadIdType_Handheld};
    _Static_assert(sizeof(ids)==8,"two 32-bit HID controller IDs");
    hidInitializeNpad();
    uint64_t aruid=appletGetAppletResourceUserId();
    Result result=serviceDispatchIn(hidGetServiceSession(),102,aruid,
        .buffer_attrs={SfBufferAttr_HipcPointer | SfBufferAttr_In},
        .buffers={{ids,sizeof(ids)}},
        .in_send_pid=true);
    if(R_FAILED(result))return result;
    return hidSetSupportedNpadStyleSet(HidNpadStyleSet_NpadStandard);
}
#endif
