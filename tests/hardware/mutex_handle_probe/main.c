/* Owned synchronous mutex-handle probe; compiled SDK is read from process params. */
#include <stdint.h>
#include <stddef.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr/mutex.h>
#include <psp2/kernel/error.h>
#include <psp2/io/fcntl.h>
static int handles[8]={-1,-1,-1,-1,-1,-1,-1,-1};
static unsigned char opened[8]={0,1,1,0,0,1,0,1};
static unsigned failed,io_failed,passes,length;
static const char *report;
static char line[128];
void *memset(void *destination,int value,size_t size)
{volatile unsigned char *p=destination;for(size_t i=0;i<size;++i)p[i]=(unsigned char)value;return destination;}
static void text(const char *s) {while(*s)line[length++]=*s++;}
static void hex(uint32_t value)
{for(unsigned i=0;i<8;++i)line[length++]="0123456789abcdef"[(value>>(28-4*i))&15];}
static int emit(int fresh)
{
    line[length++]='\n';
    int fd=sceIoOpen(report,SCE_O_WRONLY|SCE_O_CREAT|(fresh?SCE_O_TRUNC:SCE_O_APPEND),0666);
    if(fd<0) {io_failed=1;return 0;}
    int written=sceIoWrite(fd,line,length),closed=sceIoClose(fd);
    if(written!=(int)length || closed<0) {io_failed=1;return 0;}return 1;
}
static int check(int okay,const char *tag,uint32_t value)
{
    length=0;text(okay?"PASS ":"FAIL ");text(tag);text(" 0x");hex(value);
    if(okay)++passes;else failed=1;return emit(0) && okay;
}
static int release_handle(unsigned slot,int closing)
{
    int r=closing?sceKernelCloseMutex(handles[slot]):sceKernelDeleteMutex(handles[slot]);
    if(!r)handles[slot]=-1;
    return r;
}
#define REQUIRE(condition,tag,value) do {if(!check((condition),(tag),(uint32_t)(value)))goto cleanup;} while(0)
int module_start(SceSize args,void *argp)
{
    (void)args;(void)argp;
    const uint32_t *param=sceKernelGetProcessParam();
    uint32_t sdk=param && param[0]>=16?param[3]:0;
    int legacy=sdk==UINT32_C(0x030fffff),modern=sdk==UINT32_C(0x03100000);
    report=legacy?"app0:/mutex-handle-probe-legacy-v1.txt":modern?
        "app0:/mutex-handle-probe-modern-v1.txt":"app0:/mutex-handle-probe-invalid-v1.txt";
    length=0;text("mutex-handle-probe-v1");if(!emit(1))goto cleanup;
    length=0;text("VARIANT ");text(legacy?"legacy":modern?"modern":"invalid");text(" sdk=");hex(sdk);
    if(!emit(0))goto cleanup;
    REQUIRE(param!=NULL,"process_param_present",0);
    REQUIRE(param[0]>=0x30 && param[0]<=0x34,"process_param_size",param[0]);
    REQUIRE(param[1]==UINT32_C(0x32505350),"process_param_magic",param[1]);
    REQUIRE(param[2]==5 || param[2]==6,"process_param_version",param[2]);
    REQUIRE(legacy || modern,"sdk_readback",sdk);
    int r;unsigned timeout=0;
    handles[0]=sceKernelCreateMutex("owned_shared",SCE_KERNEL_ATTR_OPENABLE,0,NULL);
    REQUIRE(handles[0]>0,"shared_creator",handles[0]);
    handles[1]=sceKernelOpenMutex("owned_shared");REQUIRE(handles[1]>0,"shared_alias_a",handles[1]);
    handles[2]=sceKernelOpenMutex("owned_shared");REQUIRE(handles[2]>0,"shared_alias_b",handles[2]);
    REQUIRE(handles[0]!=handles[1] && handles[0]!=handles[2] && handles[1]!=handles[2],"fresh_alias_uids",0);
    r=sceKernelLockMutex(handles[0],1,&timeout);REQUIRE(r==0,"shared_lock_creator",r);
    r=sceKernelTryLockMutex(handles[1],1);REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_MUTEX_RECURSIVE,"shared_alias_sees_lock",r);
    r=sceKernelUnlockMutex(handles[2],1);REQUIRE(r==0,"shared_unlock_other_alias",r);
    r=sceKernelTryLockMutex(handles[1],1);REQUIRE(r==0,"shared_lock_alias",r);
    r=sceKernelUnlockMutex(handles[0],1);REQUIRE(r==0,"shared_unlock_creator",r);
    int creator=handles[0];r=release_handle(0,0);REQUIRE(r==0,"delete_creator",r);
    r=sceKernelTryLockMutex(creator,1);REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID,"deleted_creator_invalid",r);
    r=sceKernelTryLockMutex(handles[1],1);REQUIRE(r==0,"aliases_survive_creator_delete",r);
    r=sceKernelUnlockMutex(handles[2],1);REQUIRE(r==0,"survivor_cross_unlock",r);
    int first=handles[1];r=release_handle(1,1);REQUIRE(r==0,"close_alias_a",r);
    r=sceKernelCloseMutex(first);REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID,"double_close_alias_a",r);
    r=sceKernelTryLockMutex(handles[2],1);REQUIRE(r==0,"last_alias_survives",r);
    r=sceKernelUnlockMutex(handles[2],1);REQUIRE(r==0,"last_alias_unlock",r);
    int last=handles[2];r=release_handle(2,1);REQUIRE(r==0,"last_alias_close",r);
    r=sceKernelOpenMutex("owned_shared");REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UID_CANNOT_FIND_BY_NAME,"last_close_name_gone",r);
    r=sceKernelCloseMutex(last);REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID,"double_close_last",r);
    handles[3]=sceKernelCreateMutex("owned_private",0,0,NULL);REQUIRE(handles[3]>0,"private_creator",handles[3]);
    r=sceKernelOpenMutex("owned_private");REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UID_CANNOT_FIND_BY_NAME,"private_not_openable",r);
    r=release_handle(3,0);REQUIRE(r==0,"private_delete",r);
    r=sceKernelOpenMutex(NULL);REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_ILLEGAL_ADDR,"null_name",r);
    static const char long_name[]="01234567890123456789012345678901";
    r=sceKernelOpenMutex(long_name);REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UID_NAME_TOO_LONG,"open_long_name",r);
    r=sceKernelCreateMutex(long_name,SCE_KERNEL_ATTR_OPENABLE,0,NULL);
    REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UID_NAME_TOO_LONG,"create_long_name",r);
    handles[4]=sceKernelCreateMutex("owned_role_close",SCE_KERNEL_ATTR_OPENABLE,0,NULL);
    REQUIRE(handles[4]>0,"role_close_creator",handles[4]);
    handles[5]=sceKernelOpenMutex("owned_role_close");REQUIRE(handles[5]>0 && handles[5]!=handles[4],"role_close_alias",handles[5]);
    int role_creator=handles[4];r=release_handle(4,1);
    REQUIRE((uint32_t)r==(legacy?0:SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID),"close_creator_sdk_role",r);
    r=sceKernelTryLockMutex(role_creator,1);
    REQUIRE((uint32_t)r==(legacy?SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID:0),"close_creator_post_state",r);
    if(modern) {r=sceKernelUnlockMutex(role_creator,1);REQUIRE(r==0,"modern_creator_unlock",r);}
    r=sceKernelTryLockMutex(handles[5],1);REQUIRE(r==0,"role_close_alias_survives",r);
    r=sceKernelUnlockMutex(handles[5],1);REQUIRE(r==0,"role_close_alias_unlock",r);
    r=release_handle(5,1);REQUIRE(r==0,"role_close_alias_release",r);
    if(modern) {r=release_handle(4,0);REQUIRE(r==0,"modern_creator_delete",r);}
    r=sceKernelOpenMutex("owned_role_close");REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UID_CANNOT_FIND_BY_NAME,"role_close_name_gone",r);
    handles[6]=sceKernelCreateMutex("owned_role_delete",SCE_KERNEL_ATTR_OPENABLE,0,NULL);
    REQUIRE(handles[6]>0,"role_delete_creator",handles[6]);
    handles[7]=sceKernelOpenMutex("owned_role_delete");REQUIRE(handles[7]>0 && handles[7]!=handles[6],"role_delete_alias",handles[7]);
    int role_alias=handles[7];r=release_handle(7,0);
    REQUIRE((uint32_t)r==(legacy?0:SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID),"delete_opened_sdk_role",r);
    r=sceKernelTryLockMutex(role_alias,1);
    REQUIRE((uint32_t)r==(legacy?SCE_KERNEL_ERROR_UNKNOWN_MUTEX_ID:0),"delete_opened_post_state",r);
    if(modern) {r=sceKernelUnlockMutex(role_alias,1);REQUIRE(r==0,"modern_alias_unlock",r);}
    r=sceKernelTryLockMutex(handles[6],1);REQUIRE(r==0,"role_delete_creator_survives",r);
    r=sceKernelUnlockMutex(handles[6],1);REQUIRE(r==0,"role_delete_creator_unlock",r);
    if(modern) {r=release_handle(7,1);REQUIRE(r==0,"modern_alias_close",r);}
    r=release_handle(6,0);REQUIRE(r==0,"role_delete_creator_release",r);
    r=sceKernelOpenMutex("owned_role_delete");REQUIRE((uint32_t)r==SCE_KERNEL_ERROR_UID_CANNOT_FIND_BY_NAME,"role_delete_name_gone",r);
cleanup:
    for(unsigned i=0;i<8;++i)if(handles[i]>=0) {
        int result=release_handle(i,opened[i]);check(result==0,"cleanup_handle",(uint32_t)result);
    }
    if(!failed && !io_failed) {check(1,"cleanup",0);check(1,"complete",passes+1);}
    int status=(failed || io_failed)?1:0;sceKernelExitProcess(status);return status;
}
