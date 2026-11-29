#include <string.h>
#include "native_thread_context.h"
void native_thread_capture(const NativeThreadContextOps *ops,NativeThreadSample *out)
{
    *out=(NativeThreadSample){0};
    if(!ops || !ops->pause || !ops->read || !ops->resume)return;
    out->arm32=ops->arm32;
    out->pause_result=ops->pause(ops->user);
    if(out->pause_result)return;
    out->paused=true;
    struct {uint64_t before[2];NativeThreadContext context;uint64_t after[2];} guarded;
    const uint64_t canary=UINT64_C(0xc53ae91274806dbf);
    memset(&guarded,0,sizeof(guarded));
    for(unsigned i=0;i<2;++i)guarded.before[i]=guarded.after[i]=canary;
    out->read_result=ops->read(ops->user,&guarded.context);
    /* Always resume first; even error reporting can need a target-owned lock. */
    out->resume_result=ops->resume(ops->user);
    out->resumed=out->resume_result==0;
    out->guards_ok=true;
    for(unsigned i=0;i<2;++i)if(guarded.before[i]!=canary || guarded.after[i]!=canary)out->guards_ok=false;
    out->fatal=!out->resumed || !out->guards_ok;
    out->read=!out->read_result && out->guards_ok;
    if(out->read) {
        out->pc=guarded.context.pc;out->pstate=guarded.context.pstate;
        bool arm32=ops->arm32;
        out->sp=arm32?guarded.context.r[13]:guarded.context.sp;
        out->lr=arm32?guarded.context.r[14]:guarded.context.lr;
        out->fp=arm32?guarded.context.r[11]:guarded.context.fp;
    }
}
