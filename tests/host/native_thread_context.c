#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../../source/native_thread_context.c"
typedef struct {unsigned calls;bool paused,fail_pause,fail_read,fail_resume,corrupt,arm64;} Mock;
static uint32_t pause_target(void *user)
{
    Mock *m=user;assert(m->calls++==0 && !m->paused);
    if(m->fail_pause)return 0x11;
    m->paused=true;return 0;
}
static uint32_t read_target(void *user,void *data)
{
    Mock *m=user;assert(m->calls++==1 && m->paused);
    NativeThreadContext *context=data;
    memset(context,0,sizeof(*context));context->pc=0x81534de0;context->pstate=0x20000000; /* Sanitized NZCV, no mode bit. */
    context->r[13]=0x93001000;context->r[14]=0x8153209d;context->r[11]=0x93001200;
    context->sp=0xabc000000;context->lr=0xdef000000;context->fp=0x123000000;
    /* Owned enclosing canary, not a write beyond the actual stack allocation. */
    if(m->corrupt)((unsigned char *)context)[sizeof(*context)]^=1;
    return m->fail_read?0x22:0;
}
static uint32_t resume_target(void *user)
{
    Mock *m=user;assert(m->calls++==2 && m->paused);
    if(m->fail_resume)return 0x33;
    m->paused=false;return 0;
}
int main(void)
{
    for(unsigned flags=0;flags<32;++flags) {
        Mock m={.fail_pause=flags&1,.fail_read=flags&2,.fail_resume=flags&4,.corrupt=flags&8,.arm64=flags&16};
        NativeThreadContextOps ops={pause_target,read_target,resume_target,&m,!m.arm64};NativeThreadSample out;
        native_thread_capture(&ops,&out);
        if(m.fail_pause) {assert(m.calls==1 && !out.paused && !out.fatal && !out.read && !out.resumed);continue;}
        assert(m.calls==3 && out.paused && out.resumed==!m.fail_resume && out.guards_ok==!m.corrupt);
        assert(out.fatal==(m.fail_resume || m.corrupt));
        if(m.fail_read || m.corrupt)assert(!out.read && !out.pc);
        else {
            assert(out.read && out.pc==0x81534de0);
            assert(out.sp==(m.arm64?UINT64_C(0xabc000000):UINT64_C(0x93001000)));
            assert(out.lr==(m.arm64?UINT64_C(0xdef000000):UINT64_C(0x8153209d)));
        }
    }
    NativeThreadSample out;native_thread_capture(NULL,&out);assert(!out.paused && !out.fatal);
    puts("Native context: explicit0x320 ABI, guarded output, pause/read/resume ordering, all error combinations and ARM32/64 extraction passed.");
}
