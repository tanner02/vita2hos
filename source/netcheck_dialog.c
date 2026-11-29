#include <switch.h>
#include <string.h>
#include "netcheck_dialog.h"
#include "guest_memory.h"
#include "process_sdk.h"

#define ERROR(n) ((int)(0x80020400u|(n)))
#define NET_ERROR(n) ((int)(0x80100c00u|(n)))
enum { NONE,RUNNING,FINISHED };
static Mutex lock;
static struct {
    int status,mode,error;
    V2hNetCheckDialogResult result;
} dialog;

static bool optional_read(uint32_t address,size_t size)
{
    return !address || guest_memory_range((const void *)(uintptr_t)address,size,GUEST_MEMORY_READ);
}

/* No native PSN, PS3 or adhoc connection UI exists yet. Complete with an
 * explicit backend failure rather than reporting authenticated success.
 * Pumped by status/update; no guest callbacks or retained guest pointers. */
static void advance(void)
{
    if(dialog.status!=RUNNING)return;
    dialog.error=(dialog.mode==2 || dialog.mode==3)?NET_ERROR(6):ERROR(5);
    dialog.status=FINISHED;
}

int v2h_netcheck_init(const V2hNetCheckDialogParam *param)
{
    int error=0;
    mutexLock(&lock);
    if(dialog.status!=NONE)error=ERROR(1);
    else if(!param)error=ERROR(2);
    else if(!guest_memory_range(param,sizeof(*param),GUEST_MEMORY_READ))error=ERROR(3);
    else {
        V2hNetCheckDialogParam copy;
        memcpy(&copy,param,sizeof(copy));
        if(copy.mode<1 || copy.mode>7)error=NET_ERROR(2);
        else if(v2h_process_sdk_version()>=0x02000000u &&
                copy.common.magic!=0xc0d1a109u+(uint32_t)(uintptr_t)&param->common)error=ERROR(3);
        else if(!optional_read(copy.common.infobar,44) || !optional_read(copy.common.bg_color,4) ||
                !optional_read(copy.common.dimmer_color,4))error=ERROR(3);
        else if((copy.mode==2 || copy.mode==3) && copy.age_count>200)error=NET_ERROR(1);
        else if(copy.mode==4 && !copy.ps3_param)error=NET_ERROR(1);
        else if(copy.mode==7 && !copy.timeout_us)error=NET_ERROR(8);
        else if((copy.mode==2 || copy.mode==3) && copy.age_count>0 &&
                !optional_read(copy.ages,(size_t)copy.age_count*4))error=ERROR(3);
        else if(copy.mode==4 && !optional_read(copy.ps3_param,112))error=ERROR(3);
        else if(copy.mode>=5 && !optional_read(copy.group_name,8))error=ERROR(3);
        else {
            memset(&dialog,0,sizeof(dialog));
            dialog.mode=copy.mode;
            dialog.status=RUNNING;
        }
    }
    mutexUnlock(&lock);
    return error;
}

int v2h_netcheck_status(void)
{
    mutexLock(&lock);
    advance();
    int status=dialog.status;
    mutexUnlock(&lock);
    return status;
}

int v2h_netcheck_result(V2hNetCheckDialogResult *result)
{
    int error=0;
    mutexLock(&lock);
    /* In-use check precedes the provider's null/status checks. */
    if(dialog.status==NONE)error=ERROR(0x11);
    else if(!result)error=ERROR(2);
    else if(!guest_memory_range(result,sizeof(*result),GUEST_MEMORY_WRITE))error=ERROR(3);
    else if(dialog.status!=FINISHED)error=ERROR(0x10);
    else if(dialog.error)error=dialog.error;
    else memcpy(result,&dialog.result,sizeof(*result));
    mutexUnlock(&lock);
    return error;
}

int v2h_netcheck_abort(void)
{
    mutexLock(&lock);
    int error=dialog.status==NONE?ERROR(0x11):0;
    if(dialog.status==RUNNING) {
        dialog.result.result=2; /* Explicit caller-requested abort. */
        dialog.error=0;
        dialog.status=FINISHED;
    }
    mutexUnlock(&lock);
    return error;
}

int v2h_netcheck_term(void)
{
    mutexLock(&lock);
    int error=dialog.status==NONE?ERROR(0x11):dialog.status!=FINISHED?ERROR(0x10):0;
    if(!error)memset(&dialog,0,sizeof(dialog));
    mutexUnlock(&lock);
    return error;
}

void v2h_netcheck_update(void)
{
    mutexLock(&lock);advance();mutexUnlock(&lock);
}
void v2h_netcheck_finish(void)
{
    mutexLock(&lock);memset(&dialog,0,sizeof(dialog));mutexUnlock(&lock);
}
