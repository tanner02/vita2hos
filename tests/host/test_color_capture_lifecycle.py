#!/usr/bin/env python3
"""Compile the exact SceGxm color-capture lifecycle helpers against host fakes."""
from __future__ import annotations

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "source/modules/SceGxm.c"
START = "typedef struct GxmColorCapturePending {"
END = "static int shader_creation_error("

C_PREFIX = r'''
#include <assert.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int held; } Mutex;
static int mutex_depth;
static void mutexLock(Mutex *mutex) { assert(mutex && !mutex->held); mutex->held=1; ++mutex_depth; }
static void mutexUnlock(Mutex *mutex) { assert(mutex && mutex->held && mutex_depth==1); mutex->held=0; --mutex_depth; }

typedef struct FakeMemBlock { unsigned id; bool freed; unsigned char data[32]; } *DkMemBlock;
typedef int DkCmdBuf;
typedef int DkQueue;
typedef struct { uint64_t epoch; uint32_t index,width,height,pitch,format,gamma,bytes,phases; } GxmDrawCaptureColor;
typedef struct SceGxmContext SceGxmContext;
struct SceGxmContext {
    DkCmdBuf cmdbuf;
    struct GxmColorCapturePending *color_capture_pending;
    struct SceGxmContext *color_capture_registry_next;
    bool color_capture_registered;
};

static DkQueue g_render_queue=1;
static bool queue_error;
static unsigned cpu_reads, block_frees, write_count, wait_count, clear_count;
static unsigned written_indices[64], freed_ids[64], freed_event[64];
static unsigned event_number,clear_event,after_write_count,last_pre_write_event,last_after_write_event;
static unsigned after_written_indices[64];
static void *dkMemBlockGetCpuAddr(DkMemBlock block)
{
    assert(!mutex_depth && block && !block->freed);
    ++cpu_reads; return block->data;
}
static void dkMemBlockDestroy(DkMemBlock block)
{
    assert(!mutex_depth && block && !block->freed);
    block->freed=true; freed_ids[block_frees]=block->id;
    freed_event[block_frees]=++event_number; ++block_frees; free(block);
}
static bool dkQueueIsInErrorState(DkQueue queue)
{
    assert(!mutex_depth && queue==g_render_queue); return queue_error;
}
static void dkCmdBufClear(DkCmdBuf commands)
{
    assert(commands==7); ++clear_count; clear_event=++event_number;
}
static void fake_queue_wait_idle(void)
{
    assert(!mutex_depth); ++wait_count;
}
static bool gxm_draw_capture_color_write(const GxmDrawCaptureColor *ticket,
                                         const void *bytes,uint32_t available)
{
    assert(!mutex_depth && ticket && bytes && available>=ticket->bytes);
    if(ticket->phases==3)assert(*(const unsigned char *)bytes==0xa3);
    written_indices[write_count++]=ticket->index; last_pre_write_event=++event_number; return true;
}
static bool gxm_draw_capture_color_after_write(const GxmDrawCaptureColor *ticket,
                                               const void *bytes,uint32_t available)
{
    assert(!mutex_depth && ticket && ticket->phases==3 && bytes && available>=ticket->bytes);
    assert(*(const unsigned char *)bytes==0x5c);
    after_written_indices[after_write_count++]=ticket->index;
    last_after_write_event=++event_number; return true;
}
#define LOG(...) do { if (0) fprintf(stderr,__VA_ARGS__); } while (0)
'''

C_TESTS = r'''
static unsigned next_block_id=1;
static GxmColorCapturePending *new_node(uint32_t index)
{
    GxmColorCapturePending *node=calloc(1,sizeof(*node)); assert(node);
    node->block=calloc(1,sizeof(*node->block)); assert(node->block);
    node->block->id=next_block_id++;
    node->allocation_size=16;
    node->ticket=(GxmDrawCaptureColor){.epoch=42,.index=index,.width=2,.height=2,
        .pitch=8,.format=1,.gamma=0,.bytes=16,.phases=1};
    return node;
}
static void expect_no_writes(void) { assert(write_count==0 && after_write_count==0 && cpu_reads==0); }
static void test_unsubmitted(void)
{
    SceGxmContext c={.cmdbuf=7}; GxmColorCapturePending *a=new_node(10);
    color_capture_add_pending(&c,a); assert(c.color_capture_registered && g_color_capture_contexts==&c);
    fake_queue_wait_idle(); unsigned waits=wait_count;
    color_capture_drain_context(&c); assert(wait_count==waits); expect_no_writes();
    assert(c.color_capture_pending==a && !a->block->freed && c.color_capture_registered);
    dkCmdBufClear(c.cmdbuf); color_capture_abort_unsubmitted(&c);
    expect_no_writes(); assert(block_frees==1 && !c.color_capture_pending);
    assert(!c.color_capture_registered && !g_color_capture_contexts);
}
static void test_abort_then_new_scene(void)
{
    SceGxmContext c={.cmdbuf=7}; GxmColorCapturePending *a=new_node(10);
    color_capture_add_pending(&c,a); dkCmdBufClear(c.cmdbuf); color_capture_abort_unsubmitted(&c);
    assert(block_frees==1 && write_count==0);
    GxmColorCapturePending *b=new_node(11); color_capture_add_pending(&c,b);
    color_capture_mark_submitted(&c); fake_queue_wait_idle(); color_capture_drain_context(&c);
    assert(write_count==1 && written_indices[0]==11 && cpu_reads==1 && block_frees==2);
    assert(!c.color_capture_pending && !c.color_capture_registered && !g_color_capture_contexts);
}
static void test_two_contexts(void)
{
    SceGxmContext a={.cmdbuf=7},b={.cmdbuf=7};
    color_capture_add_pending(&a,new_node(20)); color_capture_add_pending(&b,new_node(21));
    color_capture_mark_submitted(&a); fake_queue_wait_idle(); color_capture_drain_context(&a);
    assert(write_count==1 && written_indices[0]==20 && a.color_capture_pending==NULL);
    assert(b.color_capture_pending && b.color_capture_registered && g_color_capture_contexts==&b);
    color_capture_mark_submitted(&b); fake_queue_wait_idle(); color_capture_drain_context(&b);
    assert(write_count==2 && written_indices[1]==21 && !g_color_capture_contexts);
}
static void test_destroy_context(void)
{
    SceGxmContext c={.cmdbuf=7}; color_capture_add_pending(&c,new_node(30));
    color_capture_mark_submitted(&c); GxmColorCapturePending *unsubmitted=new_node(31);
    unsigned unsubmitted_id=unsubmitted->block->id; color_capture_add_pending(&c,unsubmitted);
    fake_queue_wait_idle(); color_capture_destroy_context(&c);
    assert(clear_count==1 && write_count==1 && written_indices[0]==30);
    assert(block_frees==2);
    bool unsubmitted_freed_after_clear=false;
    for (unsigned i=0;i<block_frees;++i)
        if (freed_ids[i]==unsubmitted_id) unsubmitted_freed_after_clear=freed_event[i]>clear_event;
    assert(unsubmitted_freed_after_clear);
    assert(!c.color_capture_pending && !c.color_capture_registered && !g_color_capture_contexts);
}
static void test_terminate_all(void)
{
    SceGxmContext a={.cmdbuf=7},b={.cmdbuf=7};
    color_capture_add_pending(&a,new_node(40)); color_capture_mark_submitted(&a);
    color_capture_add_pending(&b,new_node(41));
    fake_queue_wait_idle(); color_capture_drain_all_terminated();
    assert(clear_count==2 && write_count==1 && written_indices[0]==40);
    assert(block_frees==2 && !g_color_capture_contexts);
    assert(!a.color_capture_pending && !b.color_capture_pending);
    assert(!a.color_capture_registered && !b.color_capture_registered);
}
static void test_queue_error_retains(void)
{
    SceGxmContext c={.cmdbuf=7}; color_capture_add_pending(&c,new_node(50));
    color_capture_mark_submitted(&c); queue_error=true; fake_queue_wait_idle();
    color_capture_drain_context(&c);
    assert(cpu_reads==0 && write_count==0 && block_frees==0);
    assert(!c.color_capture_pending && !c.color_capture_registered && g_color_capture_retained);
    /* Production retains this list until process exit. Free only in the test
     * teardown after proving that the error path retained every allocation. */
    queue_error=false;
    while (g_color_capture_retained) {
        GxmColorCapturePending *n=g_color_capture_retained;
        g_color_capture_retained=n->next; dkMemBlockDestroy(n->block); free(n);
    }
    assert(block_frees==1 && cpu_reads==0 && write_count==0);
}

static GxmColorCapturePending *new_pair(uint32_t index,bool queued)
{
    GxmColorCapturePending *node=new_node(index);
    node->ticket.phases=3; node->allocation_size=32;
    node->after_offset=16; node->after_queued=queued;
    memset(node->block->data,0xa3,16);memset(node->block->data+16,0x5c,16);
    return node;
}
static void test_pair_submitted(void)
{
    SceGxmContext c={.cmdbuf=7};color_capture_add_pending(&c,new_pair(60,true));
    assert(cpu_reads==0 && write_count==0 && after_write_count==0);
    color_capture_mark_submitted(&c);fake_queue_wait_idle();color_capture_drain_context(&c);
    assert(write_count==1 && after_write_count==1 && written_indices[0]==60 && after_written_indices[0]==60);
    assert(last_after_write_event>last_pre_write_event && freed_event[0]>last_after_write_event);
    assert(block_frees==1 && !g_color_capture_contexts);
}
static void test_pair_abort(void)
{
    SceGxmContext c={.cmdbuf=7};color_capture_add_pending(&c,new_pair(61,true));
    fake_queue_wait_idle();color_capture_drain_context(&c);expect_no_writes();assert(block_frees==0);
    dkCmdBufClear(c.cmdbuf);color_capture_abort_unsubmitted(&c);expect_no_writes();
    assert(block_frees==1 && freed_event[0]>clear_event && !g_color_capture_contexts);
}
static void test_pair_no_after(void)
{
    SceGxmContext c={.cmdbuf=7};color_capture_add_pending(&c,new_pair(62,false));
    color_capture_mark_submitted(&c);fake_queue_wait_idle();color_capture_drain_context(&c);
    assert(write_count==1 && after_write_count==0 && block_frees==1 && !g_color_capture_contexts);
}
static void test_pair_bad_offset(void)
{
    SceGxmContext c={.cmdbuf=7};GxmColorCapturePending *node=new_pair(63,true);node->after_offset=31;
    color_capture_add_pending(&c,node);color_capture_mark_submitted(&c);fake_queue_wait_idle();color_capture_drain_context(&c);
    assert(write_count==1 && after_write_count==0 && block_frees==1 && !g_color_capture_contexts);
}
static void test_pair_contexts(void)
{
    SceGxmContext a={.cmdbuf=7},b={.cmdbuf=7};
    color_capture_add_pending(&a,new_pair(64,true));color_capture_add_pending(&b,new_pair(65,true));
    color_capture_mark_submitted(&a);fake_queue_wait_idle();color_capture_drain_context(&a);
    assert(write_count==1 && after_write_count==1 && written_indices[0]==64 && after_written_indices[0]==64);
    assert(b.color_capture_pending && b.color_capture_registered);
    dkCmdBufClear(b.cmdbuf);color_capture_abort_unsubmitted(&b);
    assert(write_count==1 && after_write_count==1 && block_frees==2 && !g_color_capture_contexts);
}
static void test_pair_queue_error(void)
{
    SceGxmContext c={.cmdbuf=7};color_capture_add_pending(&c,new_pair(66,true));
    color_capture_mark_submitted(&c);queue_error=true;fake_queue_wait_idle();color_capture_drain_context(&c);
    expect_no_writes();assert(block_frees==0 && g_color_capture_retained && !c.color_capture_pending);
    queue_error=false;
    while(g_color_capture_retained){GxmColorCapturePending *node=g_color_capture_retained;g_color_capture_retained=node->next;dkMemBlockDestroy(node->block);free(node);}
    expect_no_writes();assert(block_frees==1);
}

int main(int argc,char **argv)
{
    assert(argc==2);
    if (!strcmp(argv[1],"unsubmitted")) test_unsubmitted();
    else if (!strcmp(argv[1],"abort-new")) test_abort_then_new_scene();
    else if (!strcmp(argv[1],"contexts")) test_two_contexts();
    else if (!strcmp(argv[1],"destroy")) test_destroy_context();
    else if (!strcmp(argv[1],"terminate")) test_terminate_all();
    else if (!strcmp(argv[1],"queue-error")) test_queue_error_retains();
    else if (!strcmp(argv[1],"pair")) test_pair_submitted();
    else if (!strcmp(argv[1],"pair-abort")) test_pair_abort();
    else if (!strcmp(argv[1],"pair-no-after")) test_pair_no_after();
    else if (!strcmp(argv[1],"pair-offset")) test_pair_bad_offset();
    else if (!strcmp(argv[1],"pair-contexts")) test_pair_contexts();
    else if (!strcmp(argv[1],"pair-error")) test_pair_queue_error();
    else assert(!"unknown test case");
    assert(!mutex_depth);
    printf("color capture lifecycle %s PASS\n",argv[1]);
    return 0;
}
'''


def main() -> int:
    compiler = os.environ.get("CC", "cc")
    compiler_argv = shlex.split(compiler)
    if not compiler_argv or shutil.which(compiler_argv[0]) is None:
        print(f"SKIP color capture lifecycle: compiler unavailable ({compiler!r})")
        return 0
    text = SOURCE.read_text(encoding="utf-8")
    start = text.index(START)
    end = text.index(END, start)
    helpers = text[start:end]
    required = ("color_capture_add_pending", "color_capture_mark_submitted",
                "color_capture_drain_context", "color_capture_abort_unsubmitted",
                "color_capture_destroy_context", "color_capture_drain_all_terminated")
    if any(name not in helpers for name in required):
        raise RuntimeError("SceGxm helper extraction markers no longer contain the expected lifecycle block")
    with tempfile.TemporaryDirectory(prefix="v2h-color-capture-lifecycle-") as temporary:
        tmp = Path(temporary)
        harness = tmp / "color_capture_lifecycle.c"
        binary = tmp / "color_capture_lifecycle"
        harness.write_text(C_PREFIX + "\n" + helpers + "\n" + C_TESTS, encoding="utf-8")
        command = compiler_argv + ["-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", str(harness), "-o", str(binary)]
        subprocess.run(command, cwd=ROOT, check=True)
        env = os.environ.copy()
        env["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1"
        env["UBSAN_OPTIONS"] = "halt_on_error=1:print_stacktrace=1"
        for case in ("unsubmitted", "abort-new", "contexts", "destroy", "terminate", "queue-error",
                     "pair", "pair-abort", "pair-no-after", "pair-offset", "pair-contexts", "pair-error"):
            subprocess.run([str(binary), case], cwd=ROOT, env=env, check=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
