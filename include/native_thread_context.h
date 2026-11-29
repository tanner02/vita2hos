#ifndef NATIVE_THREAD_CONTEXT_H
#define NATIVE_THREAD_CONTEXT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Horizon ARMv8 kernel context, including its 32-bit caller path. libnx32's
 * 0x198-byte ThreadContext is not this SVC output ABI. */
typedef struct __attribute__((aligned(16))) {
    uint64_t r[29],fp,lr,sp,pc;
    uint32_t pstate,padding;
    struct {uint64_t low,high;} vector[32];
    uint32_t fpcr,fpsr;
    uint64_t tpidr;
} NativeThreadContext;
#ifdef __cplusplus
#define NATIVE_CONTEXT_ASSERT static_assert
#else
#define NATIVE_CONTEXT_ASSERT _Static_assert
#endif
NATIVE_CONTEXT_ASSERT(sizeof(NativeThreadContext)==0x320,"Horizon context ABI");
NATIVE_CONTEXT_ASSERT(offsetof(NativeThreadContext,pc)==0x100,"Horizon PC offset");
NATIVE_CONTEXT_ASSERT(offsetof(NativeThreadContext,vector)==0x110,"Horizon SIMD offset");
#undef NATIVE_CONTEXT_ASSERT

typedef struct {
    uint32_t (*pause)(void *user);
    uint32_t (*read)(void *user,void *context);
    uint32_t (*resume)(void *user);
    void *user;
    bool arm32; /* Known process ISA; returned PSTATE has mode bits masked. */
} NativeThreadContextOps;
typedef struct {
    uint32_t pause_result,read_result,resume_result;
    bool paused,read,resumed,guards_ok,fatal,arm32;
    uint64_t pc,sp,lr,fp;
    uint32_t pstate;
} NativeThreadSample;
/* No logging or allocation. Resume is attempted after every successful pause,
 * including a failed context read. Fatal results require native process exit. */
#ifdef __cplusplus
extern "C"
#endif
void native_thread_capture(const NativeThreadContextOps *ops,NativeThreadSample *out);
#endif
