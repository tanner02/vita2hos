#include "config.h"

#include <deko3d.h>
#include <psp2/gxm.h>
#include <psp2/kernel/error.h>
#include <psp2/kernel/threadmgr.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdatomic.h>
#include <switch.h>

#include "modules/SceGxm.h"
#include "circ_buf.h"
#include "deko_utils.h"
#include "log.h"
#include "module.h"
#include "uam_compiler_iface_c.h"
#include "native_fpscr.h"
#include "gxm/shader_input_capture.h"
#include "util.h"
#include "vita3k_shader_recompiler_iface_c.h"

#include "gxm/gxm_to_dk.h"
#include "gxm/util.h"
#include "gxm/draw.h"
#include "gxm/ordered_draw.h"
#include "gxm/ring.h"
#include "gxm/viewport.h"
#include "gxm/region_clip.h"
#include "gxm/notification.h"
#include "gxm/fragment_control.h"
#include "gxm/uniform_staging.h"
#include "gxm/blend.h"
#include "gxm/draw_capture.h"
#include "gxm/shader_code.h"
#include "gxm/program_registry.h"
#include "gxm/program_ref.h"
#include "gxm/texture_layout.h"
#include "gxm/texture_staging.h"
#include "gxm/texture_cache.h"
#include "gxm/shader_identity.h"
#include "gxm/compiled_cache.h"
#include "gxm/cache_async.h"
#include "gxm/texture_usage.h"
#include "gxm/depth_staging.h"
#include "gxm/driver_memory.h"
#include "modules/SceSysmem.h"

#define DUMP_SHADER_SPIRV     0
#define DUMP_SHADER_GLSL      0
#define ENABLE_SHADER_DUMP_CB 0

typedef struct SceGxmContext {
    SceGxmContextParams params;
    DkMemBlock cmdbuf_memblock;
    uint32_t cmdbuf_offset;
    DkCmdBuf cmdbuf;
    GxmStagingBlock *command_staging;
    struct {
        DkMemBlock memblock;
        uint32_t size, offset;
    } vertex_rb, fragment_rb;
    DkMemBlock gxm_vert_unif_block_memblock;
    DkMemBlock gxm_frag_unif_block_memblock;
    GxmTextureStaging *texture_staging;
    GxmDepthStaging *depth_staging;
    GxmUniformStaging *uniform_staging;
    GxmStagingPool staging_pool;
    GxmTextureCache texture_cache;
    struct GxmColorCapturePending *color_capture_pending;
    struct SceGxmContext *color_capture_registry_next;
    bool color_capture_registered;
    struct {
        uint64_t scene_start, retire_wait, retire_release, textures, uniforms;
        uint64_t texture_lookup,texture_cache,texture_prepare,texture_descriptors;
        uint64_t texture_source_bytes;
        uint64_t command_bytes, framebuffer_primitives;
        unsigned command_blocks;
        unsigned draws, texture_batches, texture_cache_hits, texture_uploads;
    } timing;
    /* Dynamic state */
    struct {
        struct {
            uint32_t head;
        } vertex_rb, fragment_rb;
        uint32_t used_textures;
        const SceGxmVertexProgram *vertex_program;
        const SceGxmFragmentProgram *fragment_program;
        const void *vertex_streams[SCE_GXM_MAX_VERTEX_STREAMS];
        const void *vertex_uniform_buffers[SCE_GXM_MAX_UNIFORM_BUFFERS];
        const void *fragment_uniform_buffers[SCE_GXM_MAX_UNIFORM_BUFFERS];
        const SceGxmRenderTarget *render_target;
        const SceGxmColorSurfaceInner *color_surface;
        SceGxmColorSurfaceInner color_snapshot;
        GxmColorStoreRect color_store_rect;
        const SceGxmDepthStencilSurface *ds_surface;
        SceGxmDepthStencilSurface ds_snapshot;
        SceGxmSyncObject *fragment_sync_object;
        bool in_scene;
        bool two_sided_mode;
        GxmFragmentControl fragment_control;
        GxmViewportState viewport;
        GxmRegionClip region_clip;
        DkRasterizerState rasterizer;
        uint32_t front_point_line_width;
        DkColorState color;
        DkBlendState blend;
        DkColorWriteState color_write;
        DkDepthStencilState depth_stencil;
        struct {
            uint8_t ref;
            uint8_t compare_mask;
            uint8_t write_mask;
        } front_stencil, back_stencil;
        SceGxmTextureInner textures[GXM_TEXTURE_BINDING_COUNT];
        uint32_t yuv_profiles[2];
        dk_surface_t background_ds;
        struct {
            void *cpu_addr;
            DkGpuAddr gpu_addr;
            bool allocated;
        } vertex_default_uniform, fragment_default_uniform;
        /* Dirty state tracking */
        union {
            struct {
                uint32_t vertex_shader : 1;
                uint32_t fragment_shader : 1;
                uint32_t depth_stencil : 1;
                uint32_t front_stencil : 1;
                uint32_t back_stencil : 1;
                uint32_t color_write : 1;
                uint32_t textures : 1;
                uint32_t vertex_default_uniform : 1;
                uint32_t fragment_default_uniform : 1;
                uint32_t vertex_streams : 1;
                uint32_t blend : 1;
                uint32_t rasterizer : 1;
                uint32_t viewport : 1;
                uint32_t point_line_width : 1;
            } bit;
            uint32_t raw;
        } dirty;
    } state;
} SceGxmContext;
static_assert(sizeof(SceGxmContext) <= SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE,
              "Oversized SceGxmContext");

typedef struct SceGxmSyncObject {
    DkFence fence;
} SceGxmSyncObject;

typedef struct SceGxmRegisteredProgram {
    const SceGxmProgram *programHeader;
} SceGxmRegisteredProgram;

typedef struct SceGxmShaderPatcher {
    SceGxmShaderPatcherParams params;
    SceGxmShaderPatcherId *registered_programs;
    uint32_t registered_count;
} SceGxmShaderPatcher;

typedef struct SceGxmVertexProgram {
    DkVtxAttribState dk_attributes[SCE_GXM_MAX_VERTEX_ATTRIBUTES];
    uint32_t used_streams;
    const SceGxmProgram *program; /* Caller-owned GXP, independent of registration ID. */
    GxmProgramRef ref;
    uint32_t default_uniform_count;
    uint16_t texture_mask;
    GxmUniformLayout uniform_layout;
    SceGxmVertexAttribute *attributes;
    unsigned int attributeCount;
    SceGxmVertexStream *streams;
    unsigned int streamCount;
    DkShader dk_shader;
    char captured_identity[40];
} SceGxmVertexProgram;

typedef struct SceGxmFragmentProgram {
    const SceGxmProgram *program;
    GxmProgramRef ref;
    uint32_t default_uniform_count;
    uint16_t texture_mask;
    bool reads_fragment_color;
    GxmUniformLayout uniform_layout;
    SceGxmOutputRegisterFormat outputFormat;
    SceGxmMultisampleMode multisampleMode;
    SceGxmBlendInfo blendInfo;
    GxmBlendState blend;
    DkShader dk_shader;
    char captured_identity[40];
} SceGxmFragmentProgram;

typedef struct SceGxmRenderTarget {
    SceGxmRenderTargetParams params;
    GxmDriverMemory driver_memory;
    dk_surface_t shadow_color_surface;
    dk_surface_t shadow_ds_surface;
    dk_surface_t resolved_color_surface;
} SceGxmRenderTarget;

typedef struct {
    DkFence *new_fence;
    DkFence *old_fence;
    void *callback_data;
} DisplayQueueEntry;

typedef struct {
    uint32_t tail;
    uint32_t head;
    uint32_t num_entries;
    DisplayQueueEntry *entries;
    uint32_t display_queue_max_pending_count;
    SceGxmDisplayQueueCallback *display_queue_callback;
    uint32_t display_queue_callback_data_size;
    atomic_bool exit_thread;
    SceUID thid;
    UEvent ready_evflag;
    UEvent pending_evflag;
} DisplayQueueControlBlock;

/* Vita3K's shader recompiler */
typedef GxmViewportUniform GXMRenderVertUniformBlock;

typedef GxmFragmentUniform GXMRenderFragUniformBlock;

/* Global state */

static bool g_gxm_initialized;

static DkDevice g_dk_device;
static DkQueue g_render_queue;
static DkMemBlock g_notification_region_memblock;
static DisplayQueueControlBlock *g_display_queue;
static GxmShaderCode *g_shader_code_blocks;
static Mutex g_shader_code_lock;
static atomic_uint g_shader_failure_budget = 64;

typedef struct GxmColorCapturePending {
    GxmDrawCaptureColor ticket;
    DkMemBlock block;
    uint32_t allocation_size, after_offset;
    bool after_queued;
    bool submitted;
    struct GxmColorCapturePending *next;
} GxmColorCapturePending;

/* Only contexts with a matching color ticket join this list. The registry
 * mutex protects list membership and pending-node ownership, never GPU waits
 * or file writes. */
static Mutex g_color_capture_lock;
static SceGxmContext *g_color_capture_contexts;
static GxmColorCapturePending *g_color_capture_retained;

static void color_capture_register_locked(SceGxmContext *context)
{
    if (context->color_capture_registered) return;
    context->color_capture_registry_next=g_color_capture_contexts;
    g_color_capture_contexts=context;
    context->color_capture_registered=true;
}

static void color_capture_unregister_locked(SceGxmContext *context)
{
    if (!context->color_capture_registered) return;
    SceGxmContext **slot=&g_color_capture_contexts;
    while (*slot && *slot!=context) slot=&(*slot)->color_capture_registry_next;
    if (*slot==context) *slot=context->color_capture_registry_next;
    context->color_capture_registry_next=NULL;
    context->color_capture_registered=false;
}

static void color_capture_add_pending(SceGxmContext *context,GxmColorCapturePending *pending)
{
    mutexLock(&g_color_capture_lock);
    pending->next=context->color_capture_pending;
    context->color_capture_pending=pending;
    color_capture_register_locked(context);
    mutexUnlock(&g_color_capture_lock);
}

static void color_capture_mark_submitted(SceGxmContext *context)
{
    mutexLock(&g_color_capture_lock);
    for (GxmColorCapturePending *entry=context->color_capture_pending;entry;entry=entry->next)
        entry->submitted=true;
    mutexUnlock(&g_color_capture_lock);
}

static GxmColorCapturePending *color_capture_detach_submitted(SceGxmContext *context,
                                                               bool detach_all,
                                                               bool clear_commands)
{
    GxmColorCapturePending *detached=NULL;
    mutexLock(&g_color_capture_lock);
    if (clear_commands && context->color_capture_pending) dkCmdBufClear(context->cmdbuf);
    GxmColorCapturePending **slot=&context->color_capture_pending;
    while (*slot) {
        GxmColorCapturePending *entry=*slot;
        if (!detach_all && !entry->submitted) { slot=&entry->next;continue; }
        *slot=entry->next;
        entry->next=detached;
        detached=entry;
    }
    if (!context->color_capture_pending) color_capture_unregister_locked(context);
    mutexUnlock(&g_color_capture_lock);
    return detached;
}

static void color_capture_finish_nodes(GxmColorCapturePending *nodes)
{
    if (!nodes) return;
    if (dkQueueIsInErrorState(g_render_queue)) {
        mutexLock(&g_color_capture_lock);
        while (nodes) {
            GxmColorCapturePending *next=nodes->next;
            nodes->next=g_color_capture_retained;
            g_color_capture_retained=nodes;
            nodes=next;
        }
        mutexUnlock(&g_color_capture_lock);
        LOG("GXM_DRAW_COLOR_CAPTURE queue error; retaining pending GPU readback storage");
        return;
    }
    while (nodes) {
        GxmColorCapturePending *next=nodes->next;
        if (nodes->submitted) {
            void *pixels=dkMemBlockGetCpuAddr(nodes->block);
            bool saved=pixels && gxm_draw_capture_color_write(&nodes->ticket,pixels,
                                                               nodes->allocation_size);
            LOG("GXM_DRAW_COLOR_CAPTURE epoch=%016" PRIx64 " index=%u saved=%u",
                nodes->ticket.epoch,nodes->ticket.index,(unsigned)saved);
            if(nodes->ticket.phases==3 && nodes->after_queued) {
                const void *after=NULL;
                if(pixels && nodes->after_offset<=nodes->allocation_size &&
                   nodes->ticket.bytes<=nodes->allocation_size-nodes->after_offset)
                    after=(const char *)pixels+nodes->after_offset;
                bool after_saved=after &&
                    gxm_draw_capture_color_after_write(&nodes->ticket,after,
                        nodes->allocation_size-nodes->after_offset);
                LOG("GXM_DRAW_COLOR_CAPTURE_AFTER epoch=%016" PRIx64 " index=%u saved=%u",
                    nodes->ticket.epoch,nodes->ticket.index,(unsigned)after_saved);
            }
        }
        if (nodes->block) dkMemBlockDestroy(nodes->block);
        free(nodes);
        nodes=next;
    }
}

static void color_capture_drain_context(SceGxmContext *context)
{
    color_capture_finish_nodes(color_capture_detach_submitted(context,false,false));
}

/* Call only after dkCmdBufClear has discarded any unsubmitted image copies. */
static void color_capture_abort_unsubmitted(SceGxmContext *context)
{
    GxmColorCapturePending *detached=NULL;
    mutexLock(&g_color_capture_lock);
    GxmColorCapturePending **slot=&context->color_capture_pending;
    while (*slot) {
        GxmColorCapturePending *entry=*slot;
        if (entry->submitted) { slot=&entry->next;continue; }
        *slot=entry->next;
        entry->next=detached;
        detached=entry;
    }
    if (!context->color_capture_pending) color_capture_unregister_locked(context);
    mutexUnlock(&g_color_capture_lock);
    color_capture_finish_nodes(detached);
}

static void color_capture_destroy_context(SceGxmContext *context)
{
    color_capture_finish_nodes(color_capture_detach_submitted(context,true,true));
}

static void color_capture_drain_all_terminated(void)
{
    GxmColorCapturePending *detached=NULL;
    mutexLock(&g_color_capture_lock);
    while (g_color_capture_contexts) {
        SceGxmContext *context=g_color_capture_contexts;
        g_color_capture_contexts=context->color_capture_registry_next;
        if (context->color_capture_pending) dkCmdBufClear(context->cmdbuf);
        GxmColorCapturePending *nodes=context->color_capture_pending;
        context->color_capture_pending=NULL;
        context->color_capture_registry_next=NULL;
        context->color_capture_registered=false;
        while (nodes) {
            GxmColorCapturePending *next=nodes->next;
            nodes->next=detached;
            detached=nodes;
            nodes=next;
        }
    }
    mutexUnlock(&g_color_capture_lock);
    color_capture_finish_nodes(detached);
}

static int shader_creation_error(const char *operation, const char *phase,
                                  const void *program, int result)
{
    unsigned remaining = atomic_load_explicit(&g_shader_failure_budget, memory_order_relaxed);
    while (remaining && !atomic_compare_exchange_weak_explicit(&g_shader_failure_budget,
        &remaining, remaining - 1, memory_order_relaxed, memory_order_relaxed)) {}
    if (remaining) {
        LOG("GXM_SHADER_FAILURE operation=%s phase=%s program=%p result=0x%08x",
            operation, phase, program, (unsigned)result);
        if (remaining == 1) LOG("GXM shader failure log budget exhausted");
    }
    return result;
}

static int SceGxmDisplayQueue_thread(SceSize args, void *argp);

#if DUMP_SHADER_SPIRV
static void dump_shader_spirv(const char *prefix, const uint32_t *spirv, uint32_t num_instr)
{
    static uint32_t cnt = 0;
    char name[128];
    snprintf(name, sizeof(name), VITA2HOS_DUMP_SHADER_PATH "/%s_%d.spv", prefix, cnt++);
    util_write_binary_file(name, spirv, num_instr * sizeof(uint32_t));
}
#endif

#if DUMP_SHADER_GLSL
static void dump_shader_glsl(const char *prefix, const char *glsl)
{
    static uint32_t cnt = 0;
    char name[128];
    snprintf(name, sizeof(name), VITA2HOS_DUMP_SHADER_PATH "/%s_%d.glsl", prefix, cnt++);
    util_write_text_file(name, glsl);
}
#endif

#if ENABLE_SHADER_DUMP_CB
static bool shader_dump_cb(const char *ext, const char *dump)
{
    LOG("Shader dumper CB: %s: %s", ext, dump);
    return true;
}
#define SHADER_DUMP_CB shader_dump_cb
#else
#define SHADER_DUMP_CB NULL
#endif

EXPORT(SceGxm, 0xB0F1E4EC, int, sceGxmInitialize, const SceGxmInitializeParams *params)
{
    DkQueueMaker queue_maker;
    uint32_t display_queue_num_entries;

    if (g_gxm_initialized)
        return SCE_GXM_ERROR_ALREADY_INITIALIZED;
    atomic_store_explicit(&g_shader_failure_budget, 64, memory_order_relaxed);

    /* Create graphics queue */
    dkQueueMakerDefaults(&queue_maker, g_dk_device);
    queue_maker.flags = DkQueueFlags_Graphics;
    g_render_queue = dkQueueCreate(&queue_maker);

    /* Create memory block for the "notification region" */
    g_notification_region_memblock =
        dk_alloc_memblock(g_dk_device, SCE_GXM_NOTIFICATION_COUNT * sizeof(uint32_t),
                          DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached);

    /* Allocate and initialize the display queue, and its worker thread */
    display_queue_num_entries = next_pow2(params->displayQueueMaxPendingCount + 1);
    g_display_queue = malloc(sizeof(DisplayQueueControlBlock) +
                             (sizeof(DisplayQueueEntry) + params->displayQueueCallbackDataSize) *
                                 display_queue_num_entries);
    assert(g_display_queue);
    g_display_queue->head = 0;
    g_display_queue->tail = 0;
    g_display_queue->num_entries = display_queue_num_entries;
    g_display_queue->entries =
        (DisplayQueueEntry *)((char *)g_display_queue + sizeof(DisplayQueueControlBlock));
    g_display_queue->display_queue_max_pending_count = params->displayQueueMaxPendingCount;
    g_display_queue->display_queue_callback = params->displayQueueCallback;
    g_display_queue->display_queue_callback_data_size = params->displayQueueCallbackDataSize;
    atomic_init(&g_display_queue->exit_thread, false);
    g_display_queue->thid = sceKernelCreateThread("SceGxmDisplayQueue", SceGxmDisplayQueue_thread,
                                                  64, 0x1000, 0, 0, NULL);
    assert(g_display_queue->thid > 0);

    for (uint32_t i = 0; i < display_queue_num_entries; i++) {
        g_display_queue->entries[i].callback_data =
            (char *)g_display_queue->entries +
            (sizeof(DisplayQueueEntry) * display_queue_num_entries) +
            i * params->displayQueueCallbackDataSize;
    }

    ueventCreate(&g_display_queue->ready_evflag, true);
    ueventCreate(&g_display_queue->pending_evflag, true);

    sceKernelStartThread(g_display_queue->thid, sizeof(g_display_queue), &g_display_queue);

    g_gxm_initialized = true;

    return 0;
}

EXPORT(SceGxm, 0xB627DE66, int, sceGxmTerminate)
{
    if (!g_gxm_initialized)
        return SCE_GXM_ERROR_UNINITIALIZED;
    atomic_store(&g_display_queue->exit_thread, true);
    ueventSignal(&g_display_queue->pending_evflag);
    int ret = sceKernelWaitThreadEnd(g_display_queue->thid, NULL, NULL);
    if (ret != 0)
        return ret;
    ret = sceKernelDeleteThread(g_display_queue->thid);
    if (ret != 0)
        return ret;

    free(g_display_queue);
    g_display_queue = NULL;
    /* Code can still be referenced by submitted command lists after its
     * program wrapper is released. Retain it until the queue is idle here. */
    dkQueueWaitIdle(g_render_queue);
    color_capture_drain_all_terminated();
    mutexLock(&g_shader_code_lock);
    gxm_shader_code_clear(&g_shader_code_blocks);
    mutexUnlock(&g_shader_code_lock);
    dkMemBlockDestroy(g_notification_region_memblock);
    g_notification_region_memblock = NULL;
    dkQueueDestroy(g_render_queue);
    g_render_queue = NULL;

    g_gxm_initialized = false;
    return 0;
}

/* Extra commands (including ordered framebuffer reads) can exceed the guest
 * VDM ring. Keep overflow blocks immutable until scene retirement. Deko's
 * callback has no error return; allocation failure must terminate this native
 * process rather than let its writer continue with insufficient storage. */
static void context_add_command_memory(void *user, DkCmdBuf cmdbuf, size_t minimum)
{
    SceGxmContext *context = user;
    if (!minimum || minimum > UINT32_MAX - (DK_MEMBLOCK_ALIGNMENT - 1U))
        svcExitProcess();
    uint32_t size = ((uint32_t)minimum + DK_MEMBLOCK_ALIGNMENT - 1U) &
                    ~(DK_MEMBLOCK_ALIGNMENT - 1U);
    if (size < 65536U) size = 65536U;
    GxmStagingBlock *entry = gxm_staging_acquire(&context->staging_pool, g_dk_device, size,
        DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!entry) svcExitProcess();
    entry->next = context->command_staging;
    context->command_staging = entry;
    context->timing.command_blocks++;
    context->timing.command_bytes+=size;
    dkCmdBufAddMemory(cmdbuf, entry->block, 0, size);
}

EXPORT(SceGxm, 0xE84CE5B4, int, sceGxmCreateContext, const SceGxmContextParams *params,
       SceGxmContext **context)
{
    DkCmdBufMaker cmdbuf_maker;
    if (!params || !context || !params->hostMem) return SCE_GXM_ERROR_INVALID_POINTER;
    if (params->hostMemSize < sizeof(SceGxmContext)) return SCE_GXM_ERROR_INVALID_VALUE;
    /* Snapshot before clearing host memory, which may contain the parameters. */
    SceGxmContextParams snapshot=*params;
    const void *addresses[]={snapshot.vdmRingBufferMem,snapshot.vertexRingBufferMem,snapshot.fragmentRingBufferMem};
    uint32_t sizes[]={snapshot.vdmRingBufferMemSize,snapshot.vertexRingBufferMemSize,snapshot.fragmentRingBufferMemSize};
    DkMemBlock blocks[3]; uint32_t offsets[3];
    for (unsigned i=0;i<3;i++) {
        VitaMemBlockInfo *block=SceSysmem_get_vita_memblock_info_for_addr(addresses[i]);
        if (!block || !block->dk_memblock ||
            !gxm_ring_span((uintptr_t)block->base,block->size,(uintptr_t)addresses[i],sizes[i],&offsets[i]))
            return SCE_GXM_ERROR_INVALID_VALUE;
        blocks[i]=block->dk_memblock;
    }
    SceGxmContext *ctx=snapshot.hostMem;
    memset(ctx,0,sizeof(*ctx)); ctx->params=snapshot;
    ctx->staging_pool.max_bytes=32U*1024U*1024U;
    ctx->staging_pool.max_count=256;
    /* Optional regression isolation, sampled only when a context is created.
     * Zero retention preserves the existing GPU-idle retirement boundary but
     * allocates fresh transient storage instead of reusing retired blocks. */
    FILE *no_reuse=fopen(VITA2HOS_ROOT_PATH "/staging-reuse-disabled.enabled","rb");
    if(no_reuse) {
        fclose(no_reuse);
        ctx->staging_pool.max_bytes=0;
        ctx->staging_pool.max_count=0;
    }
    LOG("GXM_STAGING_REUSE context=%p enabled=%u",ctx,(unsigned)(no_reuse==NULL));
    ctx->texture_cache.max_bytes=32U*1024U*1024U;
    ctx->texture_cache.max_count=64;
    ctx->cmdbuf_memblock=blocks[0];
    ctx->cmdbuf_offset=offsets[0];
    dkCmdBufMakerDefaults(&cmdbuf_maker,g_dk_device);
    cmdbuf_maker.userData=ctx;
    cmdbuf_maker.cbAddMem=context_add_command_memory;
    ctx->cmdbuf=dkCmdBufCreate(&cmdbuf_maker);
    assert(ctx->cmdbuf);
    dkCmdBufAddMemory(ctx->cmdbuf,blocks[0],offsets[0],sizes[0]);
    ctx->vertex_rb.memblock=blocks[1]; ctx->vertex_rb.offset=offsets[1]; ctx->vertex_rb.size=sizes[1];
    ctx->fragment_rb.memblock=blocks[2]; ctx->fragment_rb.offset=offsets[2]; ctx->fragment_rb.size=sizes[2];

    ctx->gxm_vert_unif_block_memblock = dk_alloc_memblock(
        g_dk_device, ALIGN(sizeof(GXMRenderVertUniformBlock), DK_UNIFORM_BUF_ALIGNMENT),
        DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);

    ctx->gxm_frag_unif_block_memblock = dk_alloc_memblock(
        g_dk_device, ALIGN(sizeof(GXMRenderFragUniformBlock), DK_UNIFORM_BUF_ALIGNMENT),
        DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);

    /* Init default state */
    memset(&ctx->state, 0, sizeof(ctx->state));
    ctx->state.yuv_profiles[0]=SCE_GXM_YUV_PROFILE_BT601_STANDARD;
    ctx->state.yuv_profiles[1]=SCE_GXM_YUV_PROFILE_BT709_STANDARD;

    dkRasterizerStateDefaults(&ctx->state.rasterizer);
    ctx->state.rasterizer.cullMode = DkFace_None;
    ctx->state.rasterizer.frontFace = DkFrontFace_CW;
    ctx->state.front_point_line_width = 1;

    dkColorStateDefaults(&ctx->state.color);
    dkColorWriteStateDefaults(&ctx->state.color_write);

    ctx->state.depth_stencil.depthTestEnable = true;
    ctx->state.depth_stencil.depthWriteEnable = true;
    ctx->state.depth_stencil.stencilTestEnable = true;
    ctx->state.depth_stencil.depthCompareOp = DkCompareOp_Lequal;

    ctx->state.depth_stencil.stencilFrontFailOp = DkStencilOp_Keep;
    ctx->state.depth_stencil.stencilFrontPassOp = DkStencilOp_Keep;
    ctx->state.depth_stencil.stencilFrontDepthFailOp = DkStencilOp_Keep;
    ctx->state.depth_stencil.stencilFrontCompareOp = DkCompareOp_Always;

    ctx->state.depth_stencil.stencilBackFailOp = DkStencilOp_Keep;
    ctx->state.depth_stencil.stencilBackPassOp = DkStencilOp_Keep;
    ctx->state.depth_stencil.stencilBackDepthFailOp = DkStencilOp_Keep;
    ctx->state.depth_stencil.stencilBackCompareOp = DkCompareOp_Always;

    ctx->state.front_stencil.ref = 0;
    ctx->state.front_stencil.compare_mask = 0;
    ctx->state.front_stencil.write_mask = 0;

    ctx->state.back_stencil.ref = 0;
    ctx->state.back_stencil.compare_mask = 0;
    ctx->state.back_stencil.write_mask = 0;

    *context = ctx;

    return 0;
}

EXPORT(SceGxm, 0xEDDC5FB2, int, sceGxmDestroyContext, SceGxmContext *context)
{
    dkQueueWaitIdle(g_render_queue);
    color_capture_destroy_context(context);
    gxm_texture_cache_clear(&context->texture_cache,&context->texture_staging);
    gxm_texture_staging_release(&context->texture_staging);
    gxm_depth_staging_release(&context->depth_staging,g_render_queue);
    gxm_uniform_staging_release(&context->uniform_staging);
    dkCmdBufDestroy(context->cmdbuf);
    gxm_staging_retire(NULL,&context->command_staging);
    gxm_staging_pool_release(&context->staging_pool);
    dkMemBlockDestroy(context->gxm_vert_unif_block_memblock);
    dkMemBlockDestroy(context->gxm_frag_unif_block_memblock);

    if (context->state.background_ds.memblock)
        dkMemBlockDestroy(context->state.background_ds.memblock);

    return 0;
}

EXPORT(SceGxm, 0x0733D8AE, void, sceGxmFinish, SceGxmContext *context)
{
    dkQueueWaitIdle(g_render_queue);
    if (context) color_capture_drain_context(context);
}

EXPORT(SceGxm, 0x8BDE825A, volatile unsigned int *, sceGxmGetNotificationRegion, void)
{
    return dkMemBlockGetCpuAddr(g_notification_region_memblock);
}

EXPORT(SceGxm, 0x6A6013E1, int, sceGxmSyncObjectCreate, SceGxmSyncObject **syncObject)
{
    SceGxmSyncObject *sync_object;

    sync_object = malloc(sizeof(*sync_object));
    if (!sync_object)
        return SCE_KERNEL_ERROR_NO_MEMORY;

    memset(sync_object, 0, sizeof(*sync_object));
    *syncObject = sync_object;

    return 0;
}

EXPORT(SceGxm, 0x889AE88C, int, sceGxmSyncObjectDestroy, SceGxmSyncObject *syncObject)
{
    free(syncObject);
    return 0;
}

EXPORT(SceGxm, 0x9F448E79, int, sceGxmNotificationWait, const SceGxmNotification *notification)
{
    DkVariable variable;
    uint32_t offset;
    if (!g_notification_region_memblock) return SCE_GXM_ERROR_INVALID_POINTER;
    int ret = gxm_notification_offset(notification,
        (uintptr_t)dkMemBlockGetCpuAddr(g_notification_region_memblock),
        SCE_GXM_NOTIFICATION_COUNT * sizeof(uint32_t), &offset);
    if (ret) return ret;

    dkVariableInitialize(&variable, g_notification_region_memblock, offset);

    while (dkVariableRead(&variable) != notification->value) {
        dkQueueWaitIdle(g_render_queue);
        if (dkVariableRead(&variable) != notification->value)
            sceKernelDelayThread(100);
    }

    return 0;
}

EXPORT(SceGxm, 0x05032658, int, sceGxmShaderPatcherCreate, const SceGxmShaderPatcherParams *params,
       SceGxmShaderPatcher **shaderPatcher)
{
    SceGxmShaderPatcher *shader_patcher;

    if (!params || !shaderPatcher)
        return SCE_GXM_ERROR_INVALID_POINTER;
    *shaderPatcher = NULL;
    shader_patcher = malloc(sizeof(*shader_patcher));
    if (!shader_patcher)
        return SCE_KERNEL_ERROR_NO_MEMORY;

    memset(shader_patcher, 0, sizeof(*shader_patcher));
    shader_patcher->params = *params;
    *shaderPatcher = shader_patcher;

    return 0;
}

EXPORT(SceGxm, 0xEAA5B100, int, sceGxmShaderPatcherDestroy, SceGxmShaderPatcher *shaderPatcher)
{
    if (!shaderPatcher)
        return SCE_GXM_ERROR_INVALID_POINTER;
    for (uint32_t i = 0; i < shaderPatcher->registered_count; ++i)
        free(shaderPatcher->registered_programs[i]);
    free(shaderPatcher->registered_programs);
    free(shaderPatcher);
    return 0;
}

EXPORT(SceGxm, 0x2B528462, int, sceGxmShaderPatcherRegisterProgram,
       SceGxmShaderPatcher *shaderPatcher, const SceGxmProgram *programHeader,
       SceGxmShaderPatcherId *programId)
{
    SceGxmRegisteredProgram *shader_patcher_id;

    if (!programId)
        return shader_creation_error("register", "output", programHeader, SCE_GXM_ERROR_INVALID_POINTER);
    *programId = NULL;
    if (!shaderPatcher || !programHeader)
        return shader_creation_error("register", "arguments", programHeader, SCE_GXM_ERROR_INVALID_POINTER);
    shader_patcher_id = malloc(sizeof(*shader_patcher_id));
    if (!shader_patcher_id)
        return shader_creation_error("register", "allocation", programHeader, SCE_KERNEL_ERROR_NO_MEMORY);

    memset(shader_patcher_id, 0, sizeof(*shader_patcher_id));
    shader_patcher_id->programHeader = programHeader;

    int ret = gxm_program_registry_add(&shaderPatcher->registered_programs,
                                        &shaderPatcher->registered_count, shader_patcher_id);
    if (ret != 0) {
        free(shader_patcher_id);
        return shader_creation_error("register", "registry", programHeader, ret);
    }

    *programId = shader_patcher_id;

    return 0;
}

EXPORT(SceGxm, 0xF103AF8A, int, sceGxmShaderPatcherUnregisterProgram,
       SceGxmShaderPatcher *shaderPatcher, SceGxmShaderPatcherId programId)
{
    if (!shaderPatcher || !programId)
        return SCE_GXM_ERROR_INVALID_POINTER;
    int ret = gxm_program_registry_remove(shaderPatcher->registered_programs,
                                           &shaderPatcher->registered_count, programId);
    if (ret != 0)
        return ret;
    free(programId);
    return 0;
}

static int translate_shader_inner(DkShader *shader, const SceGxmProgram *program, pipeline_stage stage,
                            const char *prefix,
                            const SceGxmVertexAttribute *attributes, unsigned int attributeCount,
                            char captured_identity[40])
{
    memset(captured_identity,0,40);
    bool ret;
    char *glsl = NULL;
    char *identity = NULL;
    void *compiled = NULL;
    uint32_t shader_size = 0;
    uint64_t glsl_ticks = 0, uam_ticks = 0;
    DkShaderMaker shader_maker;
    if (!shader || !program)
        return SCE_GXM_ERROR_INVALID_POINTER;

    uint64_t cache_start=armGetSystemTick();
    if (!DUMP_SHADER_SPIRV && !DUMP_SHADER_GLSL && !ENABLE_SHADER_DUMP_CB) {
        VitaMemBlockInfo *block=SceSysmem_get_vita_memblock_info_for_addr(program);
        if (block && (uintptr_t)program>=(uintptr_t)block->base) {
            uintptr_t offset=(uintptr_t)program-(uintptr_t)block->base;
            if (offset<=block->size)
                identity=gxm_shader_identity(program,block->size-offset,prefix,attributes,attributeCount);
        }
    }
    if(identity && gxm_draw_capture_active())gxm_draw_capture_hash_identity(identity,captured_identity);
    bool cache_hit=identity && gxm_compiled_cache_load(gxm_translation_cache_revision,
        (uint32_t)stage,identity,&compiled,&shader_size);
    uint64_t cache_ticks=armGetSystemTick()-cache_start;
    if (cache_hit)
        LOG("GXP_CACHE_HIT stage=%s bytes=%u",prefix,shader_size);
    if (!cache_hit) {

#if DUMP_SHADER_SPIRV
        uint32_t *spirv;
        uint32_t num_instr;

        ret = convert_gxp_to_spirv_c(&spirv, &num_instr, program, prefix, false, true, false, false,
                                     attributes, attributeCount, false, false, SHADER_DUMP_CB);
        if (ret) {
            dump_shader_spirv(prefix, spirv, num_instr);
            free(spirv);
        }
#endif

        LOG("Converting shader (%s) to GLSL...", prefix);
        bool capture_text=v2h_shader_input_capture_active();uint32_t fp[4]={0};
        if(capture_text)fp[0]=v2h_native_fpscr();
        uint64_t glsl_start=armGetSystemTick();
        ret = convert_gxp_to_glsl_c(&glsl, program, prefix, false, true, false, false, attributes,
                                    attributeCount, false, false, SHADER_DUMP_CB);
        if(capture_text)fp[1]=v2h_native_fpscr();
        glsl_ticks=armGetSystemTick()-glsl_start;
        LOG("  ret: %d", ret);
#if DUMP_SHADER_GLSL
        if (ret)
            dump_shader_glsl(prefix, glsl);
#endif
        if (!ret || !glsl) {
            free(glsl);
            free(identity);
            return SCE_GXM_ERROR_INVALID_VALUE;
        }

        LOG("UAM compiling shader (%s)...", prefix);
        uint64_t uam_start=armGetSystemTick();
        if(capture_text)fp[2]=v2h_native_fpscr();
        ret = uam_compiler_compile_glsl_alloc(stage, glsl, &compiled, &shader_size);
        if(capture_text)fp[3]=v2h_native_fpscr();
        uam_ticks=armGetSystemTick()-uam_start;
        if(capture_text)v2h_shader_text_capture(identity,glsl,(uint32_t)stage,fp,ret && shader_size);
        LOG("  compile ret: %d, size: 0x%x", ret, shader_size);
        free(glsl);
        if (!ret || !shader_size) {
            free(compiled);
            free(identity);
            return SCE_GXM_ERROR_INVALID_VALUE;
        }
        if (identity) {
            cache_start=armGetSystemTick();
            gxm_compiled_cache_store(gxm_translation_cache_revision,(uint32_t)stage,
                identity,compiled,shader_size);
            cache_ticks+=armGetSystemTick()-cache_start;
        }
    }
    free(identity);

    DkMemBlock code;
    mutexLock(&g_shader_code_lock);
    int upload_result = gxm_shader_code_upload(g_dk_device, &g_shader_code_blocks,
                                              compiled, shader_size, &code);
    mutexUnlock(&g_shader_code_lock);
    free(compiled);
    if (upload_result != 0) return upload_result;
    dkShaderMakerDefaults(&shader_maker, code, 0);
    dkShaderInitialize(shader, &shader_maker);
    LOG("GXM_SHADER_TIMING program=%p size=%u stage=%s glsl_us=%" PRIu64 " uam_us=%" PRIu64 " core=%u gxp_cache_hit=%u gxp_cache_us=%" PRIu64,
        program,program->size,prefix,armTicksToNs(glsl_ticks)/1000,armTicksToNs(uam_ticks)/1000,
        svcGetCurrentProcessorNumber(),(unsigned)cache_hit,armTicksToNs(cache_ticks)/1000);

    return 0;
}

static int translate_shader(DkShader *shader, const SceGxmProgram *program, pipeline_stage stage,
                            const char *prefix,
                            const SceGxmVertexAttribute *attributes, unsigned int attributeCount,
                            char captured_identity[40])
{
    /* GLSL conversion and native UAM compilation can also perform foreground
     * filesystem operations. Defer cache writes through both where possible,
     * with balanced release on every success/failure path in the implementation. */
    v2h_gxp_cache_foreground_begin();
    int result = translate_shader_inner(shader,program,stage,prefix,attributes,attributeCount,
                                         captured_identity);
    v2h_gxp_cache_foreground_end();
    return result;
}

/* Only narrow usage when the GXP lies in an independently known allocation.
 * Static/unknown spans retain every unit instead of trusting the GXP size word. */
static uint16_t shader_texture_mask(const SceGxmProgram *program, const char *stage)
{
    uint16_t mask=UINT16_MAX;
    bool bounded=false;
    VitaMemBlockInfo *block=SceSysmem_get_vita_memblock_info_for_addr(program);
    if (block && (uintptr_t)program >= (uintptr_t)block->base) {
        uintptr_t offset=(uintptr_t)program-(uintptr_t)block->base;
        if (offset <= block->size)
            bounded=gxm_program_texture_mask(program,block->size-offset,&mask);
    }
    LOG("GXM_TEXTURE_USAGE program=%p stage=%s mask=0x%04x bounded=%u",program,stage,(unsigned)mask,(unsigned)bounded);
    return mask;
}

EXPORT(SceGxm, 0xB7BBA6D5, int, sceGxmShaderPatcherCreateVertexProgram,
       SceGxmShaderPatcher *shaderPatcher, SceGxmShaderPatcherId programId,
       const SceGxmVertexAttribute *attributes, unsigned int attributeCount,
       const SceGxmVertexStream *streams, unsigned int streamCount,
       SceGxmVertexProgram **vertexProgram)
{
    int ret;
    const char *failure_phase = "uniform-layout";
    SceGxmVertexProgram *vertex_program;

    if (!vertexProgram)
        return shader_creation_error("vertex", "output", programId, SCE_GXM_ERROR_INVALID_POINTER);
    *vertexProgram = NULL;
    if (!shaderPatcher || !programId)
        return shader_creation_error("vertex", "arguments", programId, SCE_GXM_ERROR_INVALID_POINTER);
    if (!gxm_program_registry_contains(shaderPatcher->registered_programs,
                                        shaderPatcher->registered_count, programId))
        return shader_creation_error("vertex", "registration", programId, SCE_GXM_ERROR_INVALID_VALUE);
    if (!programId->programHeader)
        return shader_creation_error("vertex", "header", programId, SCE_GXM_ERROR_INVALID_POINTER);
    ret = gxm_validate_vertex_layout(attributes, attributeCount, streams, streamCount);
    if (ret != 0)
        return shader_creation_error("vertex", "vertex-layout", programId, ret);

    vertex_program = malloc(sizeof(*vertex_program));
    if (!vertex_program)
        return shader_creation_error("vertex", "allocation", programId, SCE_KERNEL_ERROR_NO_MEMORY);

    memset(vertex_program, 0, sizeof(*vertex_program));
    atomic_init(&vertex_program->ref.count, 1);
    vertex_program->program = programId->programHeader;
    vertex_program->texture_mask = shader_texture_mask(programId->programHeader,"vert");
    vertex_program->default_uniform_count = programId->programHeader->default_uniform_buffer_count;
    if (!gxp_uniform_layout_c(programId->programHeader, &vertex_program->uniform_layout)) {
        ret = SCE_GXM_ERROR_INVALID_VALUE;
        goto fail;
    }
    if (attributeCount) {
        failure_phase = "attributes-allocation";
        vertex_program->attributes = calloc(attributeCount, sizeof(SceGxmVertexAttribute));
        if (!vertex_program->attributes) {
            ret = SCE_KERNEL_ERROR_NO_MEMORY;
            goto fail;
        }
        memcpy(vertex_program->attributes, attributes, attributeCount * sizeof(SceGxmVertexAttribute));
    }
    vertex_program->attributeCount = attributeCount;
    failure_phase = "input-metadata";
    GxmVertexInput inputs[SCE_GXM_MAX_VERTEX_ATTRIBUTES];
    for (unsigned i = 0; i < attributeCount; ++i) {
        if (!gxp_vertex_input_c(programId->programHeader, attributes[i].regIndex, i, &inputs[i])) {
            ret = SCE_GXM_ERROR_INVALID_VALUE;
            goto fail;
        }
    }
    failure_phase = "vertex-input";
    ret = gxm_build_vertex_attribute_state(attributes, attributeCount, inputs,
                                            vertex_program->dk_attributes);
    if (ret) goto fail;
    for (unsigned i = 0; i < SCE_GXM_MAX_VERTEX_ATTRIBUTES; ++i)
        if (!vertex_program->dk_attributes[i].isFixed)
            vertex_program->used_streams |= 1U << vertex_program->dk_attributes[i].bufferId;
    if (streamCount) {
        failure_phase = "streams-allocation";
        vertex_program->streams = calloc(streamCount, sizeof(SceGxmVertexStream));
        if (!vertex_program->streams) {
            ret = SCE_KERNEL_ERROR_NO_MEMORY;
            goto fail;
        }
        memcpy(vertex_program->streams, streams, streamCount * sizeof(SceGxmVertexStream));
    }
    vertex_program->streamCount = streamCount;

    failure_phase = "translation";
    ret = translate_shader(&vertex_program->dk_shader, programId->programHeader,
                           pipeline_stage_vertex, "vert",
                           attributes, attributeCount,vertex_program->captured_identity);
    if (ret != 0)
        goto fail;

    *vertexProgram = vertex_program;

    return 0;
fail:
    free(vertex_program->attributes);
    free(vertex_program->streams);
    free(vertex_program);
    return shader_creation_error("vertex", failure_phase, programId, ret);
}

EXPORT(SceGxm, 0xAC1FF2DA, int, sceGxmShaderPatcherReleaseVertexProgram,
       SceGxmShaderPatcher *shaderPatcher, SceGxmVertexProgram *vertexProgram)
{
    if (!shaderPatcher || !vertexProgram) return SCE_GXM_ERROR_INVALID_POINTER;
    bool destroy;
    int ret = gxm_program_ref_release(&vertexProgram->ref, &destroy);
    if (ret || !destroy) return ret;
    /* GPU code has independent storage retained until GXM termination. */
    free(vertexProgram->attributes);
    free(vertexProgram->streams);
    free(vertexProgram);
    return 0;
}

EXPORT(SceGxm, 0x4ED2E49D, int, sceGxmShaderPatcherCreateFragmentProgram,
       SceGxmShaderPatcher *shaderPatcher, SceGxmShaderPatcherId programId,
       SceGxmOutputRegisterFormat outputFormat, SceGxmMultisampleMode multisampleMode,
       const SceGxmBlendInfo *blendInfo, const SceGxmProgram *vertexProgram,
       SceGxmFragmentProgram **fragmentProgram)
{
    int ret;
    SceGxmFragmentProgram *fragment_program;

    if (!fragmentProgram)
        return shader_creation_error("fragment", "output", programId, SCE_GXM_ERROR_INVALID_POINTER);
    *fragmentProgram = NULL;
    if (!shaderPatcher || !programId)
        return shader_creation_error("fragment", "arguments", programId, SCE_GXM_ERROR_INVALID_POINTER);
    if (!gxm_program_registry_contains(shaderPatcher->registered_programs,
                                        shaderPatcher->registered_count, programId))
        return shader_creation_error("fragment", "registration", programId, SCE_GXM_ERROR_INVALID_VALUE);
    if (!programId->programHeader)
        return shader_creation_error("fragment", "header", programId, SCE_GXM_ERROR_INVALID_POINTER);
    fragment_program = malloc(sizeof(*fragment_program));
    if (!fragment_program)
        return shader_creation_error("fragment", "allocation", programId, SCE_KERNEL_ERROR_NO_MEMORY);

    memset(fragment_program, 0, sizeof(*fragment_program));
    atomic_init(&fragment_program->ref.count, 1);
    fragment_program->program = programId->programHeader;
    fragment_program->texture_mask = shader_texture_mask(programId->programHeader,"frag");
    fragment_program->reads_fragment_color = gxp_reads_fragment_color_c(programId->programHeader);
    fragment_program->default_uniform_count = programId->programHeader->default_uniform_buffer_count;
    if (!gxp_uniform_layout_c(programId->programHeader, &fragment_program->uniform_layout)) {
        free(fragment_program);
        return shader_creation_error("fragment", "uniform-layout", programId, SCE_GXM_ERROR_INVALID_VALUE);
    }
    fragment_program->outputFormat = outputFormat;
    fragment_program->multisampleMode = multisampleMode;
    if (blendInfo) {
        fragment_program->blendInfo = *blendInfo;
    } else {
        fragment_program->blendInfo = (SceGxmBlendInfo){
            SCE_GXM_COLOR_MASK_ALL,    SCE_GXM_BLEND_FUNC_NONE,   SCE_GXM_BLEND_FUNC_NONE,
            SCE_GXM_BLEND_FACTOR_ONE,  SCE_GXM_BLEND_FACTOR_ZERO, SCE_GXM_BLEND_FACTOR_ONE,
            SCE_GXM_BLEND_FACTOR_ZERO,
        };
    }

    ret = gxm_translate_blend(&fragment_program->blendInfo, &fragment_program->blend);
    if (ret != 0) {
        free(fragment_program);
        return shader_creation_error("fragment", "blend", programId, ret);
    }
    ret = translate_shader(&fragment_program->dk_shader, programId->programHeader,
                           pipeline_stage_fragment, "frag",
                           NULL, 0,fragment_program->captured_identity);
    if (ret != 0) {
        free(fragment_program);
        return shader_creation_error("fragment", "translation", programId, ret);
    }

    *fragmentProgram = fragment_program;

    return 0;
}

EXPORT(SceGxm, 0xBE2743D1, int, sceGxmShaderPatcherReleaseFragmentProgram,
       SceGxmShaderPatcher *shaderPatcher, SceGxmFragmentProgram *fragmentProgram)
{
    if (!shaderPatcher || !fragmentProgram) return SCE_GXM_ERROR_INVALID_POINTER;
    bool destroy;
    int ret = gxm_program_ref_release(&fragmentProgram->ref, &destroy);
    if (ret || !destroy) return ret;
    /* GPU code has independent storage retained until GXM termination. */
    free(fragmentProgram);
    return 0;
}

EXPORT(SceGxm, 0x0FD1E589, int, sceGxmShaderPatcherAddRefVertexProgram,
       SceGxmShaderPatcher *shaderPatcher, SceGxmVertexProgram *vertexProgram)
{
    if (!shaderPatcher || !vertexProgram) return SCE_GXM_ERROR_INVALID_POINTER;
    return gxm_program_ref_add(&vertexProgram->ref);
}

EXPORT(SceGxm, 0x4CD2D19F, int, sceGxmShaderPatcherAddRefFragmentProgram,
       SceGxmShaderPatcher *shaderPatcher, SceGxmFragmentProgram *fragmentProgram)
{
    if (!shaderPatcher || !fragmentProgram) return SCE_GXM_ERROR_INVALID_POINTER;
    return gxm_program_ref_add(&fragmentProgram->ref);
}

EXPORT(SceGxm, 0xA1A16FF6, int, sceGxmShaderPatcherGetVertexProgramRefCount,
       SceGxmShaderPatcher *shaderPatcher, SceGxmVertexProgram *vertexProgram, unsigned int *count)
{
    if (!shaderPatcher || !vertexProgram) return SCE_GXM_ERROR_INVALID_POINTER;
    return gxm_program_ref_get(&vertexProgram->ref, count);
}

EXPORT(SceGxm, 0x2C5550F0, int, sceGxmShaderPatcherGetFragmentProgramRefCount,
       SceGxmShaderPatcher *shaderPatcher, SceGxmFragmentProgram *fragmentProgram, unsigned int *count)
{
    if (!shaderPatcher || !fragmentProgram) return SCE_GXM_ERROR_INVALID_POINTER;
    return gxm_program_ref_get(&fragmentProgram->ref, count);
}

EXPORT(SceGxm, 0xA949A803, const SceGxmProgram *, sceGxmShaderPatcherGetProgramFromId,
       SceGxmShaderPatcherId programId)
{
    if (programId)
        return programId->programHeader;

    return NULL;
}

static int validate_render_target(const SceGxmRenderTargetParams *params)
{
    if (!params) return SCE_GXM_ERROR_INVALID_POINTER;
    if (!params->width || params->width>4096 || !params->height || params->height>4096 ||
        !params->scenesPerFrame || params->scenesPerFrame>SCE_GXM_MAX_SCENES_PER_RENDERTARGET ||
        params->multisampleMode>SCE_GXM_MULTISAMPLE_4X ||
        (params->flags&~SCE_GXM_RENDER_TARGET_CUSTOM_MULTISAMPLE_LOCATIONS))
        return SCE_GXM_ERROR_INVALID_VALUE;
    if (params->flags&SCE_GXM_RENDER_TARGET_CUSTOM_MULTISAMPLE_LOCATIONS)
        return SCE_GXM_ERROR_UNSUPPORTED;
    return 0;
}
EXPORT(SceGxm, 0xB291C959, int, sceGxmGetRenderTargetMemSize,
       const SceGxmRenderTargetParams *params, unsigned int *driverMemSize)
{
    if (!driverMemSize) return SCE_GXM_ERROR_INVALID_POINTER;
    int result=validate_render_target(params);
    return result ? result : gxm_driver_memory_size(sizeof(SceGxmRenderTarget),driverMemSize);
}
EXPORT(SceGxm, 0x207AF96B, int, sceGxmCreateRenderTarget, const SceGxmRenderTargetParams *params,
       SceGxmRenderTarget **renderTarget)
{
    if (!g_gxm_initialized) return SCE_GXM_ERROR_UNINITIALIZED;
    if (!renderTarget) return SCE_GXM_ERROR_INVALID_POINTER;
    int result=validate_render_target(params);
    if (result) return result;
    /* Params may reside in a caller-supplied driver allocation. */
    SceGxmRenderTargetParams snapshot=*params;
    GxmDriverMemory driver={0};
    result=gxm_driver_memory_acquire(snapshot.driverMemBlock,sizeof(SceGxmRenderTarget),&driver);
    if (result) return result;
    SceGxmRenderTarget *target=driver.base;
    memset(target,0,sizeof(*target));
    target->params=snapshot;target->driver_memory=driver;
    const DkMsMode mode=snapshot.multisampleMode==SCE_GXM_MULTISAMPLE_4X ? DkMsMode_4x :
        snapshot.multisampleMode==SCE_GXM_MULTISAMPLE_2X ? DkMsMode_2x : DkMsMode_1x;
    if (!dk_render_surfaces_create(g_dk_device,&target->shadow_color_surface,&target->shadow_ds_surface,
            &target->resolved_color_surface,snapshot.width,snapshot.height,mode)) {
        gxm_driver_memory_release(&driver);
        return SCE_GXM_ERROR_OUT_OF_MEMORY;
    }
    *renderTarget=target;
    return 0;
}
EXPORT(SceGxm, 0x49553737, int, sceGxmRenderTargetGetDriverMemBlock,
       const SceGxmRenderTarget *target,SceUID *driverMemBlock)
{
    if (!target || !driverMemBlock) return SCE_GXM_ERROR_INVALID_POINTER;
    *driverMemBlock=target->driver_memory.uid;
    return 0;
}
EXPORT(SceGxm, 0x0B94C50A, int, sceGxmDestroyRenderTarget, SceGxmRenderTarget *target)
{
    if (!target) return SCE_GXM_ERROR_INVALID_POINTER;
    /* Scene command lists reference the shadow images until queue completion. */
    if (g_render_queue) { dkQueueFlush(g_render_queue);dkQueueWaitIdle(g_render_queue); }
    GxmDriverMemory driver=target->driver_memory;
    dk_surface_destroy(&target->shadow_color_surface);
    dk_surface_destroy(&target->shadow_ds_surface);
    dk_surface_destroy(&target->resolved_color_surface);
    return gxm_driver_memory_release(&driver);
}

EXPORT(SceGxm, 0x14BD831F, void, sceGxmSetFrontDepthFunc, SceGxmContext *context,
       SceGxmDepthFunc depthFunc)
{
    context->state.depth_stencil.depthCompareOp = gxm_depth_func_to_dk_compare_op(depthFunc);
    context->state.dirty.bit.depth_stencil = true;

    if (!context->state.two_sided_mode)
        sceGxmSetBackDepthFunc(context, depthFunc);
}

EXPORT(SceGxm, 0xF32CBF34, void, sceGxmSetFrontDepthWriteEnable, SceGxmContext *context,
       SceGxmDepthWriteMode enable)
{
    context->state.depth_stencil.depthWriteEnable = (enable == SCE_GXM_DEPTH_WRITE_ENABLED) ? 1 : 0;
    context->state.dirty.bit.depth_stencil = true;

    if (!context->state.two_sided_mode)
        sceGxmSetBackDepthWriteEnable(context, enable);
}

EXPORT(SceGxm, 0x8FA6FE44, void, sceGxmSetFrontStencilRef, SceGxmContext *context,
       unsigned int sref)
{
    context->state.front_stencil.ref = sref;
    context->state.dirty.bit.front_stencil = true;

    if (!context->state.two_sided_mode)
        context->state.dirty.bit.back_stencil = true;
}

EXPORT(SceGxm, 0xB042A4D2, void, sceGxmSetBackDepthFunc, SceGxmContext *context,
       SceGxmDepthFunc depthFunc)
{
    /* Unsupported */
}

EXPORT(SceGxm, 0xC18B706B, void, sceGxmSetBackDepthWriteEnable, SceGxmContext *context,
       SceGxmDepthWriteMode enable)
{
    /* Unsupported */
}

EXPORT(SceGxm, 0x866A0517, void, sceGxmSetBackStencilRef, SceGxmContext *context, unsigned int sref)
{
    context->state.back_stencil.ref = sref;
    context->state.dirty.bit.back_stencil = true;
}

EXPORT(SceGxm, 0xB8645A9A, void, sceGxmSetFrontStencilFunc, SceGxmContext *context,
       SceGxmStencilFunc func, SceGxmStencilOp stencilFail, SceGxmStencilOp depthFail,
       SceGxmStencilOp depthPass, unsigned char compareMask, unsigned char writeMask)
{

    context->state.depth_stencil.stencilFrontFailOp = gxm_stencil_op_to_dk_stencil_op(stencilFail);
    context->state.depth_stencil.stencilFrontDepthFailOp =
        gxm_stencil_op_to_dk_stencil_op(depthFail);
    context->state.depth_stencil.stencilFrontPassOp = gxm_stencil_op_to_dk_stencil_op(depthPass);
    context->state.depth_stencil.stencilFrontCompareOp = gxm_stencil_func_to_dk_compare_op(func);
    context->state.front_stencil.compare_mask = compareMask;
    context->state.front_stencil.write_mask = writeMask;
    context->state.dirty.bit.depth_stencil = true;
    context->state.dirty.bit.front_stencil = true;

    if (!context->state.two_sided_mode)
        context->state.dirty.bit.back_stencil = true;
}

EXPORT(SceGxm, 0x1A68C8D2, void, sceGxmSetBackStencilFunc, SceGxmContext *context,
       SceGxmStencilFunc func, SceGxmStencilOp stencilFail, SceGxmStencilOp depthFail,
       SceGxmStencilOp depthPass, unsigned char compareMask, unsigned char writeMask)
{
    context->state.depth_stencil.stencilBackFailOp = gxm_stencil_op_to_dk_stencil_op(stencilFail);
    context->state.depth_stencil.stencilBackDepthFailOp =
        gxm_stencil_op_to_dk_stencil_op(depthFail);
    context->state.depth_stencil.stencilBackPassOp = gxm_stencil_op_to_dk_stencil_op(depthPass);
    context->state.depth_stencil.stencilBackCompareOp = gxm_stencil_func_to_dk_compare_op(func);
    context->state.back_stencil.compare_mask = compareMask;
    context->state.back_stencil.write_mask = writeMask;
    context->state.dirty.bit.depth_stencil = true;
    context->state.dirty.bit.back_stencil = true;
}

static void fragment_control_changed(SceGxmContext *context)
{
    /* The shared helper uniforms are replayed with the viewport state. */
    context->state.dirty.bit.viewport = true;
    context->state.dirty.bit.color_write = true;
}

EXPORT(SceGxm, 0x575958A8, void, sceGxmSetFrontFragmentProgramEnable, SceGxmContext *context,
       SceGxmFragmentProgramMode mode)
{
    if (!context) return;
    if (gxm_fragment_control_set(&context->state.fragment_control, false, mode)) {
        LOG("sceGxmSetFrontFragmentProgramEnable: invalid mode 0x%x", mode);
        return;
    }
    fragment_control_changed(context);
}

EXPORT(SceGxm, 0xE26B4834, void, sceGxmSetBackFragmentProgramEnable, SceGxmContext *context,
       SceGxmFragmentProgramMode mode)
{
    if (!context) return;
    if (gxm_fragment_control_set(&context->state.fragment_control, true, mode)) {
        LOG("sceGxmSetBackFragmentProgramEnable: invalid mode 0x%x", mode);
        return;
    }
    fragment_control_changed(context);
}

EXPORT(SceGxm, 0x0DE9AEB7, void, sceGxmSetTwoSidedEnable, SceGxmContext *context,
       SceGxmTwoSidedMode mode)
{
    if (!context) return;
    if (mode != SCE_GXM_TWO_SIDED_ENABLED && mode != SCE_GXM_TWO_SIDED_DISABLED) {
        LOG("sceGxmSetTwoSidedEnable: invalid mode 0x%x", mode);
        return;
    }
    context->state.two_sided_mode = mode == SCE_GXM_TWO_SIDED_ENABLED;
    context->state.dirty.bit.rasterizer = true;
    context->state.dirty.bit.depth_stencil = true;
    context->state.dirty.bit.front_stencil = true;
    context->state.dirty.bit.back_stencil = true;
    fragment_control_changed(context);
}

void sceGxmSetViewport(SceGxmContext *context,
       float xOffset, float xScale, float yOffset, float yScale, float zOffset, float zScale)
{
    if (!context)
        return;
    if (!gxm_viewport_set(&context->state.viewport, xOffset, xScale, yOffset, yScale,
                          zOffset, zScale)) {
        LOG("sceGxmSetViewport: invalid transform");
        return;
    }
    context->state.dirty.bit.viewport = true;
}

EXPORT(SceGxm, 0x814F61EB, void, sceGxmSetViewportEnable, SceGxmContext *context,
       SceGxmViewportMode enable)
{
    if (!context)
        return;
    if (enable != SCE_GXM_VIEWPORT_ENABLED && enable != SCE_GXM_VIEWPORT_DISABLED) {
        LOG("sceGxmSetViewportEnable: invalid mode %u", (unsigned)enable);
        return;
    }
    context->state.viewport.disabled = enable == SCE_GXM_VIEWPORT_DISABLED;
    context->state.dirty.bit.viewport = true;
}

EXPORT(SceGxm, 0x70C86868, void, sceGxmSetRegionClip, SceGxmContext *context,
       SceGxmRegionClipMode mode, unsigned int xMin, unsigned int yMin,
       unsigned int xMax, unsigned int yMax)
{
    if (!context)
        return;
    if (gxm_region_clip_set(&context->state.region_clip, mode, xMin, yMin, xMax, yMax))
        LOG("sceGxmSetRegionClip: invalid mode %u", (unsigned)mode);
}

EXPORT(SceGxm, 0x60CF708E, void, sceGxmSetDefaultRegionClipAndViewport,
       SceGxmContext *context, unsigned int xMax, unsigned int yMax)
{
    if (!context)
        return;
    float width = (float)xMax + 1, height = (float)yMax + 1;
    gxm_viewport_set(&context->state.viewport, width * 0.5f, width * 0.5f,
                     height * 0.5f, -height * 0.5f, 0.5f, 0.5f);
    context->state.dirty.bit.viewport = true;
    gxm_region_clip_set(&context->state.region_clip, SCE_GXM_REGION_CLIP_OUTSIDE,
                        0, 0, xMax, yMax);
}

static void set_vita3k_gxm_uniform_blocks(SceGxmContext *context, float width, float height)
{
    GXMRenderVertUniformBlock vert_unif;
    DkViewport viewport;
    gxm_viewport_translate(&context->state.viewport, width, height, &viewport, &vert_unif);
    dkCmdBufSetViewports(context->cmdbuf, 0, &viewport, 1);

    bool color_enabled;
    GXMRenderFragUniformBlock frag_unif = gxm_fragment_control_uniform(
        &context->state.fragment_control, context->state.two_sided_mode, &color_enabled);
    frag_unif.color_surface_gamma=gxm_fragment_color_surface_gamma(
        gxm_color_surface_enabled(context->state.color_surface),
        context->state.color_surface ? context->state.color_surface->gamma : 0U);

    dkCmdBufPushConstants(context->cmdbuf,
                          dkMemBlockGetGpuAddr(context->gxm_vert_unif_block_memblock),
                          ALIGN(sizeof(vert_unif), DK_UNIFORM_BUF_ALIGNMENT), 0,
                          sizeof(vert_unif), &vert_unif);
    dkCmdBufBindUniformBuffer(context->cmdbuf, DkStage_Vertex, 2 /* hardcoded */,
                              dkMemBlockGetGpuAddr(context->gxm_vert_unif_block_memblock),
                              ALIGN(sizeof(vert_unif), DK_UNIFORM_BUF_ALIGNMENT));

    dkCmdBufPushConstants(context->cmdbuf,
                          dkMemBlockGetGpuAddr(context->gxm_frag_unif_block_memblock),
                          ALIGN(sizeof(frag_unif), DK_UNIFORM_BUF_ALIGNMENT), 0,
                          sizeof(frag_unif), &frag_unif);
    dkCmdBufBindUniformBuffer(context->cmdbuf, DkStage_Fragment, 3 /* hardcoded */,
                              dkMemBlockGetGpuAddr(context->gxm_frag_unif_block_memblock),
                              ALIGN(sizeof(frag_unif), DK_UNIFORM_BUF_ALIGNMENT));
}

static int depth_plane_span(void *address,size_t required,void **data,size_t *available)
{
    *data=NULL;*available=0;
    if (!address || !required) return 0;
    VitaMemBlockInfo *block=SceSysmem_get_vita_memblock_info_for_addr(address);
    if (!block) return SCE_GXM_ERROR_INVALID_POINTER;
    uintptr_t at=(uintptr_t)address,base=(uintptr_t)block->base;
    if (at<base || at-base>=block->size || required>block->size-(at-base))
        return SCE_GXM_ERROR_INVALID_VALUE;
    *data=address;*available=block->size-(at-base);
    return 0;
}
static int prepare_depth_staging(const SceGxmDepthStencilSurface *surface,
    const SceGxmRenderTargetParams *params,SceGxmSyncObject *dependency,GxmDepthStaging **out)
{
    *out=NULL;
    if (!surface || !sceGxmDepthStencilSurfaceIsEnabled(surface)) return 0;
    bool load=(surface->zlsControl&SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED)!=0;
    bool store=(surface->zlsControl&SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED)!=0;
    if ((!load && !store) || (!surface->depthData && !surface->stencilData)) return 0;
    if (params->multisampleMode!=SCE_GXM_MULTISAMPLE_NONE) return SCE_GXM_ERROR_UNSUPPORTED;
    uint32_t width=params->width,height=params->height;
    GxmDepthTransfer plan;
    uint32_t stride=(((surface->zlsControl>>3)&255u)+1)*32;
    int result=gxm_depth_transfer_plan(&plan,gxm_ds_surface_get_format(surface),
        gxm_ds_surface_get_type(surface),width,height,stride,(width+7)&~7u);
    if (result) return result;
    void *depth,*stencil;size_t depth_size,stencil_size;
    result=depth_plane_span(surface->depthData,plan.depth_bytes,&depth,&depth_size);
    if (result) return result;
    result=depth_plane_span(surface->stencilData,plan.stencil_bytes,&stencil,&stencil_size);
    if (result) return result;
    /* The GPU-side fence wait recorded below cannot order a CPU snapshot. */
    if (load && dependency && dkFenceWait(&dependency->fence,-1)!=DkResult_Success)
        return SCE_GXM_ERROR_DRIVER;
    uint32_t background;
    memcpy(&background,&surface->backgroundDepth,sizeof(background));
    return gxm_depth_staging_prepare(g_dk_device,&plan,depth,depth_size,stencil,stencil_size,
        background,sceGxmDepthStencilSurfaceGetBackgroundStencil(surface),load,store,out);
}

EXPORT(SceGxm, 0x8734FF4E, int, sceGxmBeginScene, SceGxmContext *context, unsigned int flags,
       const SceGxmRenderTarget *renderTarget, const SceGxmValidRegion *validRegion,
       SceGxmSyncObject *vertexSyncObject, SceGxmSyncObject *fragmentSyncObject,
       const SceGxmColorSurface *colorSurface, const SceGxmDepthStencilSurface *depthStencil)
{
    if (!context || !renderTarget)
        return SCE_GXM_ERROR_INVALID_POINTER;

    uint16_t rt_width = renderTarget->params.width;
    uint16_t rt_height = renderTarget->params.height;
    DkViewport viewport = { 0.0f, 0.0f, (float)rt_width, (float)rt_height, 0.0f, 1.0f };
    DkScissor scissor = { 0, 0, rt_width, rt_height };
    SceGxmColorSurfaceInner *color_surface_inner = (SceGxmColorSurfaceInner *)colorSurface;

    if (context->state.in_scene)
        return SCE_GXM_ERROR_WITHIN_SCENE;

    if (validRegion && (validRegion->xMax >= rt_width || validRegion->yMax >= rt_height))
        return SCE_GXM_ERROR_INVALID_VALUE;

    GxmColorStoreRect color_store_rect={0};
    if (gxm_color_surface_enabled(color_surface_inner)) {
        int result=gxm_color_surface_store_rect(color_surface_inner,rt_width,rt_height,
            &color_store_rect);
        if (result) return result;
    }

    /* Without downscale, Vita exposes raw sample storage. A resolved native
     * color image cannot represent that layout. Gamma-correct sample resolve
     * also needs an explicit shader path. Validate before scene changes. */
    if (renderTarget->params.multisampleMode!=SCE_GXM_MULTISAMPLE_NONE &&
        gxm_color_surface_enabled(color_surface_inner) &&
        (!color_surface_inner->downscale || color_surface_inner->gamma))
        return SCE_GXM_ERROR_UNSUPPORTED;

    GxmDepthStaging *next_depth=NULL;
    memset(&context->timing,0,sizeof(context->timing));
    context->timing.scene_start=armGetSystemTick();
    int depth_result=prepare_depth_staging(depthStencil,&renderTarget->params,fragmentSyncObject,&next_depth);
    if (depth_result) return depth_result;

    /* BeginScene resets the transform to the default region, while retaining
     * the viewport enable mode. Later setters are replayed at the next draw. */
    sceGxmSetDefaultRegionClipAndViewport(context, validRegion ? validRegion->xMax : rt_width - 1U,
                                         validRegion ? validRegion->yMax : rt_height - 1U);

    if (context->texture_staging || context->uniform_staging || context->depth_staging ||
        context->command_staging || context->color_capture_pending) {
        /* The previous scene was submitted by EndScene. Reuse its temporary
         * blocks only after the GPU is finished; every new draw still gets
         * its own snapshot. Idle storage is bounded per context. */
        uint64_t retire_start=armGetSystemTick();
        dkQueueWaitIdle(g_render_queue);
        color_capture_drain_context(context);
        /* Reset the writer to the guest ring before releasing the most recent
         * overflow block, which deko otherwise retains as its default slice. */
        dkCmdBufClear(context->cmdbuf);
        color_capture_abort_unsubmitted(context);
        dkCmdBufAddMemory(context->cmdbuf,context->cmdbuf_memblock,context->cmdbuf_offset,
                          context->params.vdmRingBufferMemSize);
        context->timing.retire_wait=armGetSystemTick()-retire_start;
        retire_start=armGetSystemTick();
        gxm_staging_retire(&context->staging_pool,&context->texture_staging);
        gxm_staging_retire(&context->staging_pool,&context->uniform_staging);
        gxm_staging_retire(&context->staging_pool,&context->command_staging);
        gxm_depth_staging_release(&context->depth_staging,g_render_queue);
        context->timing.retire_release=armGetSystemTick()-retire_start;
    }
    context->depth_staging=next_depth;

    LOG_DEBUG("sceGxmBeginScene to renderTarget %p, fragmentSyncObject: %p, "
        "w: %" PRId32 ", h: %" PRId32 ", stride: %" PRId32 ", CPU addr: %p",
        renderTarget, fragmentSyncObject,
        color_surface_inner ? color_surface_inner->width : 0,
        color_surface_inner ? color_surface_inner->height : 0,
        color_surface_inner ? color_surface_inner->strideInPixels : 0,
        gxm_color_surface_data(color_surface_inner));

    dkCmdBufClear(context->cmdbuf);
    /* Retired allocations may now carry different contents at the same GPU
     * addresses. Drop data/uniform, texture and descriptor cache state before
     * any of this scene's draws can consume those refreshed snapshots. */
    dkCmdBufBarrier(context->cmdbuf,DkBarrier_Full,DkInvalidateFlags_L2Cache |
        DkInvalidateFlags_Shader | DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    DkImageView color_view=renderTarget->shadow_color_surface.view;
    /* Keep load/store copies byte-preserving. Only render attachment access
     * decodes the destination for blending and encodes RGB on write. */
    if (gxm_color_surface_enabled(color_surface_inner) && color_surface_inner->gamma==1)
        color_view.format=DkImageFormat_RGBA8_Unorm_sRGB;
    dkCmdBufBindRenderTarget(context->cmdbuf, &color_view,
                             &renderTarget->shadow_ds_surface.view);
    DkMultisampleState multisample;
    dkMultisampleStateDefaults(&multisample);
    multisample.mode=multisample.rasterizerMode=renderTarget->shadow_color_surface.ms_mode;
    dkMultisampleStateSetLocations(&multisample,NULL,0);
    dkCmdBufBindMultisampleState(context->cmdbuf,&multisample);
    /* Maxwell's sample-mask methods accept 16 bits. deko3d forwards the
     * argument unchanged; reserved high bits trigger a GPU method error. */
    dkCmdBufSetSampleMask(context->cmdbuf,0xffffu);
    dkCmdBufSetViewports(context->cmdbuf, 0, &viewport, 1);
    dkCmdBufSetScissors(context->cmdbuf, 0, &scissor, 1);
    DkRasterizerState rasterizer = gxm_effective_rasterizer(&context->state.rasterizer,
                                                          context->state.two_sided_mode);
    dkCmdBufBindRasterizerState(context->cmdbuf, &rasterizer);
    dkCmdBufBindColorState(context->cmdbuf, &context->state.color);

    context->state.vertex_rb.head = 0;
    context->state.fragment_rb.head = 0;

    /* Wait until the framebuffer is swapped out before writing to it */
    if (fragmentSyncObject)
        dkCmdBufWaitFence(context->cmdbuf, &fragmentSyncObject->fence);

    /* A render target can be reused with different guest color buffers. Load
     * the selected buffer rather than retaining the last shadow image's color. */
    if (gxm_color_surface_enabled(color_surface_inner)) {
        DkImage source;
        if (dk_image_for_gxm_color_surface(g_dk_device, &source, color_surface_inner)) {
            dkCmdBufBarrier(context->cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache);
            dk_cmdbuf_copy_image(context->cmdbuf, &source, color_surface_inner->width,
                color_surface_inner->height, &renderTarget->shadow_color_surface.image,
                rt_width, rt_height);
            dkCmdBufBarrier(context->cmdbuf, DkBarrier_Full, DkInvalidateFlags_Image);
        } else {
            LOG("sceGxmBeginScene: unsupported or invalid color surface");
        }
    }

    if (next_depth && (depthStencil->zlsControl&SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED)) {
        DkImageView transfer=renderTarget->shadow_ds_surface.view;
        transfer.format=DkImageFormat_ZF32_X24S8;
        depth_result=gxm_depth_staging_upload(next_depth,context->cmdbuf,&transfer);
        if (depth_result) {
            dkCmdBufClear(context->cmdbuf);
            gxm_depth_staging_release(&context->depth_staging,g_render_queue);
            return depth_result;
        }
    } else if (!depthStencil || !sceGxmDepthStencilSurfaceIsEnabled(depthStencil)) {
        dkCmdBufClearDepthStencil(context->cmdbuf,true,1.0f,0xFF,0);
    } else {
        dkCmdBufClearDepthStencil(context->cmdbuf,true,depthStencil->backgroundDepth,0xFF,
                                  sceGxmDepthStencilSurfaceGetBackgroundStencil(depthStencil));
    }

    /* Mark all state as dirty to make sure we bind everything before the first draw call */
    context->state.dirty.raw = ~(uint32_t)0;
    context->state.render_target = renderTarget;
    if (color_surface_inner) context->state.color_snapshot=*color_surface_inner;
    context->state.color_surface = color_surface_inner ? &context->state.color_snapshot : NULL;
    context->state.color_store_rect=color_store_rect;
    if (depthStencil) context->state.ds_snapshot=*depthStencil;
    context->state.ds_surface = depthStencil ? &context->state.ds_snapshot : NULL;
    context->state.fragment_sync_object = fragmentSyncObject;
    context->state.in_scene = true;

    return 0;
}

EXPORT(SceGxm, 0xFE300E2F, int, sceGxmEndScene, SceGxmContext *context,
       const SceGxmNotification *vertexNotification, const SceGxmNotification *fragmentNotification)
{
    if (!context)
        return SCE_GXM_ERROR_INVALID_POINTER;
    if (!context->state.in_scene)
        return SCE_GXM_ERROR_NOT_WITHIN_SCENE;

    DkCmdList cmd_list;
    DkVariable variable;
    uint32_t notification_offsets[2];
    DkImage color_surface_image;
    const SceGxmRenderTarget *const render_target = context->state.render_target;
    const dk_surface_t *const shadow_color_surface = &render_target->shadow_color_surface;
    const dk_surface_t *const shadow_ds_surface = &render_target->shadow_ds_surface;
    const SceGxmColorSurfaceInner *const gxm_color_surface = context->state.color_surface;
    const SceGxmDepthStencilSurface *const gxm_ds_surface = context->state.ds_surface;
    bool discard_color;
    bool discard_stencil;

    LOG_DEBUG("sceGxmEndScene");

    /* Validate both addresses before appending any completion commands. */
    const SceGxmNotification *notifications[2] = {vertexNotification, fragmentNotification};
    for (unsigned i = 0; i < 2; ++i) {
        if (!notifications[i]) continue;
        if (!g_notification_region_memblock) return SCE_GXM_ERROR_INVALID_POINTER;
        int ret = gxm_notification_offset(notifications[i],
            (uintptr_t)dkMemBlockGetCpuAddr(g_notification_region_memblock),
            SCE_GXM_NOTIFICATION_COUNT * sizeof(uint32_t), &notification_offsets[i]);
        if (ret) return ret;
    }

    if (vertexNotification) {
        dkVariableInitialize(&variable, g_notification_region_memblock, notification_offsets[0]);
        dkCmdBufSignalVariable(context->cmdbuf, &variable, DkVarOp_Set, vertexNotification->value,
                               DkPipelinePos_Rasterizer);
    }

    /* Wait for fragments to be completed before the copy/discard */
    dkCmdBufBarrier(context->cmdbuf, DkBarrier_Fragments, 0);

    /* Check whether we need to discard the color and/or depth/stencil surfaces */
    discard_color = !gxm_color_surface_enabled(gxm_color_surface);
    discard_stencil = !gxm_ds_surface || !sceGxmDepthStencilSurfaceIsEnabled(gxm_ds_surface) ||
                      !(gxm_ds_surface->zlsControl & SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED);

    /* Copy from the shadow color surface to the GXM color surface */
    if (discard_color) {
        dkCmdBufDiscardColor(context->cmdbuf, 0);
    } else {
        if (dk_image_for_gxm_color_surface(g_dk_device, &color_surface_image, gxm_color_surface)) {
            LOG_DEBUG("Copying color surface: shadow -> GXM");
            const DkImage *source=dk_surface_resolve_color(context->cmdbuf,shadow_color_surface,
                &render_target->resolved_color_surface);
            if (!source) return SCE_GXM_ERROR_DRIVER;
            GxmColorStoreRect clip=context->state.color_store_rect;
            bool full=!clip.x && !clip.y && clip.width==gxm_color_surface->width &&
                clip.height==gxm_color_surface->height;
            if (full) dk_cmdbuf_copy_image(context->cmdbuf, source,
                                 shadow_color_surface->width, shadow_color_surface->height,
                                 &color_surface_image, gxm_color_surface->width,
                                 gxm_color_surface->height);
            else if (clip.width && clip.height) {
                DkImageView source_view,destination_view;
                dkImageViewDefaults(&source_view,source);
                dkImageViewDefaults(&destination_view,&color_surface_image);
                DkImageRect rect={clip.x,clip.y,0,clip.width,clip.height,1};
                dkCmdBufBlitImage(context->cmdbuf,&source_view,&rect,
                    &destination_view,&rect,0,1);
            }
        }
    }

    bool depth_store=!discard_stencil && context->depth_staging;
    if (depth_store) {
        DkImageView transfer=shadow_ds_surface->view;
        transfer.format=DkImageFormat_ZF32_X24S8;
        int result=gxm_depth_staging_download(context->depth_staging,context->cmdbuf,&transfer);
        if (result) return result;
    } else {
        dkCmdBufDiscardDepthStencil(context->cmdbuf);
    }
    /* Forced stores export CPU planes before completion can become visible. */
    if (!depth_store && fragmentNotification) {
        dkVariableInitialize(&variable,g_notification_region_memblock,notification_offsets[1]);
        dkCmdBufSignalVariable(context->cmdbuf,&variable,DkVarOp_Set,fragmentNotification->value,
                               DkPipelinePos_Bottom);
    }
    cmd_list=dkCmdBufFinishList(context->cmdbuf);
    dkQueueSubmitCommands(g_render_queue,cmd_list);
    color_capture_mark_submitted(context);
    if (depth_store) {
        int result=gxm_depth_staging_finish_store(context->depth_staging,g_render_queue);
        if (result) {
            context->state.in_scene=false;
            return result;
        }
        if (fragmentNotification) {
            dkCmdBufClear(context->cmdbuf);
            dkVariableInitialize(&variable,g_notification_region_memblock,notification_offsets[1]);
            dkCmdBufSignalVariable(context->cmdbuf,&variable,DkVarOp_Set,fragmentNotification->value,
                                   DkPipelinePos_Bottom);
            dkQueueSubmitCommands(g_render_queue,dkCmdBufFinishList(context->cmdbuf));
        }
    }
    /* Queue fences must follow submission of this scene, including CPU export. */
    if (context->state.fragment_sync_object)
        dkQueueSignalFence(g_render_queue,&context->state.fragment_sync_object->fence,true);
    dkQueueFlush(g_render_queue);

    context->state.in_scene = false;

    LOG("GXM_SCENE_TIMING context=%p target=%p width=%u height=%u wall_us=%" PRIu64 " retire_wait_us=%" PRIu64
        " retire_release_us=%" PRIu64 " textures_us=%" PRIu64 " uniforms_us=%" PRIu64 " draws=%u texture_batches=%u core=%u texture_cache_hits=%u texture_uploads=%u"
        " texture_lookup_us=%" PRIu64 " texture_cache_us=%" PRIu64 " texture_prepare_us=%" PRIu64
        " texture_descriptors_us=%" PRIu64 " texture_source_bytes=%" PRIu64
        " command_blocks=%u command_bytes=%" PRIu64 " framebuffer_primitives=%" PRIu64,
        context,render_target,render_target->params.width,render_target->params.height,
        armTicksToNs(armGetSystemTick()-context->timing.scene_start)/1000,
        armTicksToNs(context->timing.retire_wait)/1000,armTicksToNs(context->timing.retire_release)/1000,
        armTicksToNs(context->timing.textures)/1000,armTicksToNs(context->timing.uniforms)/1000,
        context->timing.draws,context->timing.texture_batches,svcGetCurrentProcessorNumber(),
        context->timing.texture_cache_hits,context->timing.texture_uploads,
        armTicksToNs(context->timing.texture_lookup)/1000,armTicksToNs(context->timing.texture_cache)/1000,
        armTicksToNs(context->timing.texture_prepare)/1000,armTicksToNs(context->timing.texture_descriptors)/1000,
        context->timing.texture_source_bytes,context->timing.command_blocks,
        context->timing.command_bytes,context->timing.framebuffer_primitives);

    return 0;
}

static int SceGxmDisplayQueue_thread(SceSize args, void *argp)
{
    DisplayQueueControlBlock *queue = *(DisplayQueueControlBlock **)argp;
    DisplayQueueEntry *entry;

    ueventSignal(&queue->ready_evflag);

    while (!atomic_load(&queue->exit_thread)) {
        while (CIRC_CNT(queue->head, queue->tail, queue->num_entries) > 0) {
            if (atomic_load(&queue->exit_thread))
                break;

            /* Get the first pending framebuffer swap */
            entry = &queue->entries[queue->tail];

            /* Wait until rendering finishes */
            dkFenceWait(entry->new_fence, -1);

            /* Call the user-specified callback: this sets the new framebuffer */
            queue->display_queue_callback(entry->callback_data);

            /* Signal that the old buffer has swapped out, so it can be rendered to again */
            // dkFenceSignal(entry->old_fence);

            queue->tail = (queue->tail + 1) & (queue->num_entries - 1);
            ueventSignal(&queue->ready_evflag);
        }

        if (atomic_load(&queue->exit_thread))
            break;

        waitSingle(waiterForUEvent(&queue->pending_evflag), -1);
    }

    return 0;
}

EXPORT(SceGxm, 0xEC5C26B5, int, sceGxmDisplayQueueAddEntry, SceGxmSyncObject *oldBuffer,
       SceGxmSyncObject *newBuffer, const void *callbackData)
{
    DisplayQueueControlBlock *queue = g_display_queue;

    LOG_DEBUG("sceGxmDisplayQueueAddEntry: old: %p, new: %p", oldBuffer, newBuffer);

    /* Throttle down if we already have enough pending display queue entries */
    while (CIRC_CNT(queue->head, queue->tail, queue->num_entries) ==
           queue->display_queue_max_pending_count) {
        waitSingle(waiterForUEvent(&queue->ready_evflag), -1);
    }

    /* Push the fences and the callback data to the display queue */
    queue->entries[queue->head].new_fence = &newBuffer->fence;
    queue->entries[queue->head].old_fence = &oldBuffer->fence;
    memcpy(queue->entries[queue->head].callback_data, callbackData,
           queue->display_queue_callback_data_size);
    queue->head = (queue->head + 1) & (queue->num_entries - 1);

    ueventSignal(&queue->pending_evflag);

    return 0;
}

EXPORT(SceGxm, 0xB98C5B0D, int, sceGxmDisplayQueueFinish, void)
{
    DisplayQueueControlBlock *queue = g_display_queue;

    while (CIRC_CNT(queue->head, queue->tail, queue->num_entries) > 0)
        waitSingle(waiterForUEvent(&queue->ready_evflag), -1);

    return 0;
}

EXPORT(SceGxm, 0xE1CA72AE, void, sceGxmSetCullMode, SceGxmContext *context, SceGxmCullMode mode)
{
    if (!context)
        return;
    DkFace face;
    if (gxm_translate_cull(mode, &face) != 0) {
        LOG("sceGxmSetCullMode: unsupported mode 0x%x", mode);
        return;
    }
    context->state.rasterizer.cullMode = face;
    context->state.dirty.bit.rasterizer = true;
}

static void set_polygon_mode(SceGxmContext *context, SceGxmPolygonMode mode, bool back)
{
    if (!context) return;
    DkPolygonMode translated;
    if (gxm_translate_polygon(mode, &translated)) {
        LOG("sceGxmSetPolygonMode: invalid mode 0x%x", mode);
        return;
    }
    if (back) context->state.rasterizer.polygonModeBack = translated;
    else context->state.rasterizer.polygonModeFront = translated;
    context->state.dirty.bit.rasterizer = true;
}
EXPORT(SceGxm, 0xFD93209D, void, sceGxmSetFrontPolygonMode, SceGxmContext *context,
       SceGxmPolygonMode mode)
{
    set_polygon_mode(context, mode, false);
}
EXPORT(SceGxm, 0xF66EC6FE, void, sceGxmSetBackPolygonMode, SceGxmContext *context,
       SceGxmPolygonMode mode)
{
    set_polygon_mode(context, mode, true);
}

EXPORT(SceGxm, 0x06752183, void, sceGxmSetFrontPointLineWidth, SceGxmContext *context,
       unsigned int width)
{
    if (!context || context->state.front_point_line_width == width)
        return;
    context->state.front_point_line_width = width;
    context->state.dirty.bit.point_line_width = true;
}

EXPORT(SceGxm, 0x31FF8ABD, void, sceGxmSetVertexProgram, SceGxmContext *context,
       const SceGxmVertexProgram *vertexProgram)
{
    if (gxm_texture_usage_select(&context->state.used_textures,true,
            vertexProgram ? vertexProgram->texture_mask : UINT16_MAX))
        context->state.dirty.bit.textures = true;
    context->state.vertex_program = vertexProgram;
    context->state.dirty.bit.vertex_shader = true;
}

EXPORT(SceGxm, 0xAD2F48D9, void, sceGxmSetFragmentProgram, SceGxmContext *context,
       const SceGxmFragmentProgram *fragmentProgram)
{
    const uint32_t mask =
        ((fragmentProgram->blendInfo.colorMask & SCE_GXM_COLOR_MASK_R) ? DkColorMask_R : 0) |
        ((fragmentProgram->blendInfo.colorMask & SCE_GXM_COLOR_MASK_G) ? DkColorMask_G : 0) |
        ((fragmentProgram->blendInfo.colorMask & SCE_GXM_COLOR_MASK_B) ? DkColorMask_B : 0) |
        ((fragmentProgram->blendInfo.colorMask & SCE_GXM_COLOR_MASK_A) ? DkColorMask_A : 0);

    dkColorWriteStateSetMask(&context->state.color_write, 0, mask);
    context->state.dirty.bit.color_write = true;
    context->state.blend = fragmentProgram->blend.state;
    dkColorStateSetBlendEnable(&context->state.color, 0, fragmentProgram->blend.enabled);
    context->state.dirty.bit.blend = true;

    if (gxm_texture_usage_select(&context->state.used_textures,false,fragmentProgram->texture_mask))
        context->state.dirty.bit.textures = true;
    if (!context->state.fragment_program ||
        context->state.fragment_program->reads_fragment_color != fragmentProgram->reads_fragment_color)
        context->state.dirty.bit.textures = true;
    context->state.fragment_program = fragmentProgram;
    context->state.dirty.bit.fragment_shader = true;
}

EXPORT(SceGxm, 0x29C34DF5, int, sceGxmSetFragmentTexture, SceGxmContext *context,
       unsigned int textureIndex, const SceGxmTexture *texture)
{
    if (!context) return SCE_GXM_ERROR_INVALID_POINTER;
    int result = gxm_texture_set_binding(context->state.textures, false, textureIndex, texture);
    if (!result) context->state.dirty.bit.textures = true;
    return result;
}

EXPORT(SceGxm, 0x9EB4380F, int, sceGxmSetVertexTexture, SceGxmContext *context,
       unsigned int textureIndex, const SceGxmTexture *texture)
{
    if (!context) return SCE_GXM_ERROR_INVALID_POINTER;
    int result = gxm_texture_set_binding(context->state.textures, true, textureIndex, texture);
    if (!result) context->state.dirty.bit.textures = true;
    return result;
}

EXPORT(SceGxm, 0x16C9D339, int, _sceGxmSetVertexTexture, SceGxmContext *context,
       unsigned int textureIndex, const SceGxmTexture *texture)
{
    return sceGxmSetVertexTexture(context, textureIndex, texture);
}

EXPORT(SceGxm, 0x895DF2E9, int, sceGxmSetVertexStream, SceGxmContext *context,
       unsigned int streamIndex, const void *streamData)
{
    if (!context || !streamData)
        return SCE_GXM_ERROR_INVALID_POINTER;
    if (streamIndex >= SCE_GXM_MAX_VERTEX_STREAMS)
        return SCE_GXM_ERROR_INVALID_VALUE;
    context->state.vertex_streams[streamIndex] = streamData;
    context->state.dirty.bit.vertex_streams = true;
    return 0;
}

EXPORT(SceGxm, 0x8FA3F9C3, unsigned int, sceGxmProgramGetDefaultUniformBufferSize,
       const SceGxmProgram *program)
{
    return program->default_uniform_buffer_count * sizeof(float);
}

EXPORT(SceGxm, 0xC697CAE5, int, sceGxmSetVertexDefaultUniformBuffer, SceGxmContext *context,
       const void *uniformBuffer)
{
    VitaMemBlockInfo *block;
    uint32_t offset;

    if (!context || !uniformBuffer)
        return SCE_GXM_ERROR_INVALID_POINTER;
    block = SceSysmem_get_vita_memblock_info_for_addr(uniformBuffer);
    if (!block)
        return SCE_GXM_ERROR_INVALID_VALUE;

    offset = (uintptr_t)uniformBuffer - (uintptr_t)block->base;

    context->state.vertex_default_uniform.cpu_addr =
        dkMemBlockGetCpuAddr(block->dk_memblock) + offset;
    context->state.vertex_default_uniform.gpu_addr =
        dkMemBlockGetGpuAddr(block->dk_memblock) + offset;
    context->state.dirty.bit.vertex_default_uniform = true;

    return 0;
}

EXPORT(SceGxm, 0x97118913, int, sceGxmReserveVertexDefaultUniformBuffer, SceGxmContext *context,
       void **uniformBuffer)
{
    uint32_t size;
    if (!context || !uniformBuffer) return SCE_GXM_ERROR_INVALID_POINTER;

    if (!context->state.in_scene)
        return SCE_GXM_ERROR_NOT_WITHIN_SCENE;
    else if (!context->state.vertex_program)
        return SCE_GXM_ERROR_NULL_PROGRAM;

    size = context->state.vertex_program->default_uniform_count * sizeof(float);
    if (size == 0) {
        *uniformBuffer = NULL;
        return 0;
    }

    if (context->state.vertex_default_uniform.allocated) {
        *uniformBuffer = context->state.vertex_default_uniform.cpu_addr;
        return 0;
    }

    uint32_t relative;
    if (!gxm_ring_reserve(context->vertex_rb.size,size,&context->state.vertex_rb.head,&relative))
        return SCE_GXM_ERROR_RESERVE_FAILED;

    *uniformBuffer = context->state.vertex_default_uniform.cpu_addr =
        dkMemBlockGetCpuAddr(context->vertex_rb.memblock) + context->vertex_rb.offset + relative;
    context->state.vertex_default_uniform.gpu_addr =
        dkMemBlockGetGpuAddr(context->vertex_rb.memblock) + context->vertex_rb.offset + relative;

    context->state.vertex_default_uniform.allocated = true;
    context->state.dirty.bit.vertex_default_uniform = true;

    return 0;
}

EXPORT(SceGxm, 0xA824EB24, int, sceGxmSetFragmentDefaultUniformBuffer, SceGxmContext *context,
       const void *uniformBuffer)
{
    VitaMemBlockInfo *block;
    uint32_t offset;

    if (!context || !uniformBuffer)
        return SCE_GXM_ERROR_INVALID_POINTER;
    block = SceSysmem_get_vita_memblock_info_for_addr(uniformBuffer);
    if (!block)
        return SCE_GXM_ERROR_INVALID_VALUE;

    offset = (uintptr_t)uniformBuffer - (uintptr_t)block->base;

    context->state.fragment_default_uniform.cpu_addr =
        dkMemBlockGetCpuAddr(block->dk_memblock) + offset;
    context->state.fragment_default_uniform.gpu_addr =
        dkMemBlockGetGpuAddr(block->dk_memblock) + offset;
    context->state.dirty.bit.fragment_default_uniform = true;

    return 0;
}

EXPORT(SceGxm, 0x7B1FABB6, int, sceGxmReserveFragmentDefaultUniformBuffer, SceGxmContext *context,
       void **uniformBuffer)
{
    uint32_t size;
    if (!context || !uniformBuffer) return SCE_GXM_ERROR_INVALID_POINTER;

    if (!context->state.in_scene)
        return SCE_GXM_ERROR_NOT_WITHIN_SCENE;
    else if (!context->state.fragment_program)
        return SCE_GXM_ERROR_NULL_PROGRAM;

    size = context->state.fragment_program->default_uniform_count * sizeof(float);
    if (size == 0) {
        *uniformBuffer = NULL;
        return 0;
    }

    if (context->state.fragment_default_uniform.allocated) {
        *uniformBuffer = context->state.fragment_default_uniform.cpu_addr;
        return 0;
    }

    uint32_t relative;
    if (!gxm_ring_reserve(context->fragment_rb.size,size,&context->state.fragment_rb.head,&relative))
        return SCE_GXM_ERROR_RESERVE_FAILED;

    *uniformBuffer = context->state.fragment_default_uniform.cpu_addr =
        dkMemBlockGetCpuAddr(context->fragment_rb.memblock) + context->fragment_rb.offset + relative;
    context->state.fragment_default_uniform.gpu_addr =
        dkMemBlockGetGpuAddr(context->fragment_rb.memblock) + context->fragment_rb.offset + relative;

    context->state.fragment_default_uniform.allocated = true;
    context->state.dirty.bit.fragment_default_uniform = true;

    return 0;
}

EXPORT(SceGxm, 0x5341BD46, void *, sceGxmTextureGetData, const SceGxmTexture *texture)
{
    return gxm_texture_get_data((SceGxmTextureInner *)texture);
}

EXPORT(SceGxm, 0xE868D2B3, SceGxmTextureFormat, sceGxmTextureGetFormat,
       const SceGxmTexture *texture)
{
    return gxm_texture_get_format((SceGxmTextureInner *)texture);
}

EXPORT(SceGxm, 0xF23FCE81, SceGxmTextureGammaMode, sceGxmTextureGetGammaMode,
       const SceGxmTexture *texture)
{
    return ((SceGxmTextureInner *)texture)->gamma_mode << 27;
}

EXPORT(SceGxm, 0x5420A086, uint32_t, sceGxmTextureGetHeight, const SceGxmTexture *texture)
{
    return gxm_texture_get_height((SceGxmTextureInner *)texture);
}

EXPORT(SceGxm, 0x2DE55DA5, uint32_t, sceGxmTextureGetLodBias, const SceGxmTexture *texture)
{
    SceGxmTextureInner *inner = (SceGxmTextureInner *)texture;

    if (!texture)
        return SCE_GXM_ERROR_INVALID_POINTER;

    if (gxm_texture_get_type(inner) == SCE_GXM_TEXTURE_LINEAR_STRIDED)
        return 0;

    return inner->lod_bias;
}

EXPORT(SceGxm, 0xBE524A2C, uint32_t, sceGxmTextureGetLodMin, const SceGxmTexture *texture)
{
    SceGxmTextureInner *inner = (SceGxmTextureInner *)texture;

    if (!texture)
        return SCE_GXM_ERROR_INVALID_POINTER;

    if (gxm_texture_get_type(inner) == SCE_GXM_TEXTURE_LINEAR_STRIDED)
        return 0;

    return inner->lod_min0 | (inner->lod_min1 << 2);
}

EXPORT(SceGxm, 0xAE7FBB51, SceGxmTextureFilter, sceGxmTextureGetMagFilter,
       const SceGxmTexture *texture)
{
    return ((SceGxmTextureInner *)texture)->mag_filter;
}

EXPORT(SceGxm, 0x920666C6, SceGxmTextureFilter, sceGxmTextureGetMinFilter,
       const SceGxmTexture *texture)
{
    SceGxmTextureInner *inner = (SceGxmTextureInner *)texture;

    if (gxm_texture_get_type(inner) == SCE_GXM_TEXTURE_LINEAR_STRIDED)
        return inner->mag_filter;
    return inner->min_filter;
}

EXPORT(SceGxm, 0xCE94CA15, SceGxmTextureMipFilter, sceGxmTextureGetMipFilter,
       const SceGxmTexture *texture)
{
    SceGxmTextureInner *inner = (SceGxmTextureInner *)texture;

    if (gxm_texture_get_type(inner) == SCE_GXM_TEXTURE_LINEAR_STRIDED)
        return SCE_GXM_TEXTURE_MIP_FILTER_DISABLED;
    return inner->mip_filter ? SCE_GXM_TEXTURE_MIP_FILTER_ENABLED
                             : SCE_GXM_TEXTURE_MIP_FILTER_DISABLED;
}

EXPORT(SceGxm, 0xF7B7B1E4, uint32_t, sceGxmTextureGetMipmapCount, const SceGxmTexture *texture)
{
    SceGxmTextureInner *inner = (SceGxmTextureInner *)texture;

    if (gxm_texture_get_type(inner) == SCE_GXM_TEXTURE_LINEAR_STRIDED)
        return 0;
    return (inner->mip_count + 1) & 0xf;
}

EXPORT(SceGxm, 0x4CC42929, uint32_t, sceGxmTextureGetMipmapCountUnsafe,
       const SceGxmTexture *texture)
{
    return (((SceGxmTextureInner *)texture)->mip_count + 1) & 0xf;
}

EXPORT(SceGxm, 0x512BB86C, int, sceGxmTextureGetNormalizeMode, const SceGxmTexture *texture)
{
    return ((SceGxmTextureInner *)texture)->normalize_mode << 31;
}

EXPORT(SceGxm, 0x0D189C30, void *, sceGxmTextureGetPalette, const SceGxmTexture *texture)
{
    SceGxmTextureBaseFormat base_format =
        gxm_texture_get_base_format(sceGxmTextureGetFormat(texture));

    return gxm_base_format_is_paletted_format(base_format) ? (void *)(texture->palette_addr << 6)
                                                           : NULL;
}

EXPORT(SceGxm, 0xB0BD52F3, uint32_t, sceGxmTextureGetStride, const SceGxmTexture *texture)
{
    SceGxmTextureInner *inner = (SceGxmTextureInner *)texture;

    if (gxm_texture_get_type(inner) != SCE_GXM_TEXTURE_LINEAR_STRIDED)
        return 0;
    return gxm_texture_get_stride_in_bytes(inner);
}

EXPORT(SceGxm, 0xF65D4917, SceGxmTextureType, sceGxmTextureGetType, const SceGxmTexture *texture)
{
    return gxm_texture_get_type((SceGxmTextureInner *)texture);
}

EXPORT(SceGxm, 0x2AE22788, SceGxmTextureAddrMode, sceGxmTextureGetUAddrMode,
       const SceGxmTexture *texture)
{
    return ((SceGxmTextureInner *)texture)->uaddr_mode;
}

EXPORT(SceGxm, 0xC037DA83, int, sceGxmTextureGetUAddrModeSafe, const SceGxmTexture *texture)
{
    SceGxmTextureInner *inner = (SceGxmTextureInner *)texture;

    if (gxm_texture_get_type(inner) == SCE_GXM_TEXTURE_LINEAR_STRIDED)
        return SCE_GXM_TEXTURE_ADDR_CLAMP;
    return inner->uaddr_mode;
}

EXPORT(SceGxm, 0x46136CA9, SceGxmTextureAddrMode, sceGxmTextureGetVAddrMode,
       const SceGxmTexture *texture)
{
    return ((SceGxmTextureInner *)texture)->vaddr_mode;
}

EXPORT(SceGxm, 0xD2F0D9C1, int, sceGxmTextureGetVAddrModeSafe, const SceGxmTexture *texture)
{
    SceGxmTextureInner *inner = (SceGxmTextureInner *)texture;

    if (gxm_texture_get_type(inner) == SCE_GXM_TEXTURE_LINEAR_STRIDED)
        return SCE_GXM_TEXTURE_ADDR_CLAMP;
    return inner->vaddr_mode;
}

EXPORT(SceGxm, 0x126A3EB3, uint32_t, sceGxmTextureGetWidth, const SceGxmTexture *texture)
{
    return gxm_texture_get_width((SceGxmTextureInner *)texture);
}

EXPORT(SceGxm, 0xDBA8D061, uint32_t, sceGxmProgramParameterGetArraySize,
       const SceGxmProgramParameter *parameter)
{
    return parameter->array_size;
}

EXPORT(SceGxm, 0x1997DC17, SceGxmParameterCategory, sceGxmProgramParameterGetCategory,
       const SceGxmProgramParameter *parameter)
{
    return parameter->category;
}

EXPORT(SceGxm, 0xBD2998D1, uint32_t, sceGxmProgramParameterGetComponentCount,
       const SceGxmProgramParameter *parameter)
{
    return parameter->component_count;
}

EXPORT(SceGxm, 0xBB58267D, uint32_t, sceGxmProgramParameterGetContainerIndex,
       const SceGxmProgramParameter *parameter)
{
    return parameter->container_index;
}

EXPORT(SceGxm, 0x6E61DDF5, uint32_t, sceGxmProgramParameterGetIndex, const SceGxmProgram *program,
       const SceGxmProgramParameter *parameter)
{
    uint32_t parameter_offset = program->parameters_offset;

    if (parameter_offset > 0)
        parameter_offset += (uintptr_t)&program->parameters_offset;
    return (uint32_t)((uintptr_t)parameter - parameter_offset) >> 4;
}

EXPORT(SceGxm, 0x6AF88A5D, const char *, sceGxmProgramParameterGetName,
       const SceGxmProgramParameter *parameter)
{
    if (!parameter)
        return NULL;
    return (const char *)((uintptr_t)parameter + parameter->name_offset);
}

EXPORT(SceGxm, 0x5C79D59A, uint32_t, sceGxmProgramParameterGetResourceIndex,
       const SceGxmProgramParameter *parameter)
{
    return parameter->resource_index;
}

EXPORT(SceGxm, 0xE6D9C4CE, SceGxmParameterSemantic, sceGxmProgramParameterGetSemantic,
       const SceGxmProgramParameter *parameter)
{
    if (parameter->category != SCE_GXM_PARAMETER_CATEGORY_ATTRIBUTE)
        return SCE_GXM_PARAMETER_SEMANTIC_NONE;

    return parameter->semantic;
}

EXPORT(SceGxm, 0xB85CC13E, uint32_t, sceGxmProgramParameterGetSemanticIndex,
       const SceGxmProgramParameter *parameter)
{
    return parameter->semantic_index & 0xf;
}

EXPORT(SceGxm, 0x7B9023C3, SceGxmParameterType, sceGxmProgramParameterGetType,
       const SceGxmProgramParameter *parameter)
{
    return parameter->type;
}

static int upload_texture_mip_chain(SceGxmContext *context, const GxmTextureMipChain *chain,
                                     const void *source, size_t source_size, DkImage *image,
                                     DkMemBlock *image_block)
{
    if (!chain->count || chain->count > GXM_TEXTURE_MAX_MIP_LEVELS ||
        source_size < chain->source_size) return SCE_GXM_ERROR_INVALID_VALUE;
    DkMemBlock levels[GXM_TEXTURE_MAX_MIP_LEVELS];
    for (unsigned i = 0; i < chain->count; ++i) {
        if (chain->offsets[i] > source_size ||
            chain->levels[i].source_size > source_size - chain->offsets[i])
            return SCE_GXM_ERROR_INVALID_VALUE;
        int ret = gxm_texture_stage_pooled(g_dk_device, &context->texture_staging,
                                     &context->staging_pool, &chain->levels[i],
            (const char *)source + chain->offsets[i], source_size - chain->offsets[i], &levels[i]);
        if (ret) return ret;
    }
    DkImageLayoutMaker maker;
    DkImageLayout layout;
    dkImageLayoutMakerDefaults(&maker, g_dk_device);
    maker.format = chain->levels[0].format;
    maker.dimensions[0] = chain->levels[0].width;
    maker.dimensions[1] = chain->levels[0].height;
    maker.mipLevels = chain->count;
    /* The installed SDK's automatic base tile can be two GOBs while its level
     * offset calculation shrinks level zero to one. Subsequent mip uploads then
     * overlap the base image. Keep allocation, transfer and sampler tiling equal. */
    if (gxm_texture_native_one_gob(&chain->levels[0])) {
        maker.flags |= DkImageFlags_CustomTileSize;
        maker.tileSize = DkTileSize_OneGob;
    }
    /* Mip chains and compressed images use native tiled storage. Copy each
     * packed linear level into its own image view. */
    dkImageLayoutInitialize(&layout, &maker);
    DkMemBlock destination;
    int ret = gxm_texture_allocate_image_pooled(g_dk_device, &context->texture_staging,
                                          &context->staging_pool,
                                          dkImageLayoutGetSize(&layout), &destination);
    if (ret) return ret;
    dkImageInitialize(image, &layout, destination, 0);
    *image_block=destination;
    dkCmdBufBarrier(context->cmdbuf, DkBarrier_Full, DkInvalidateFlags_L2Cache);
    for (unsigned i = 0; i < chain->count; ++i) {
        const GxmTextureLayout *level = &chain->levels[i];
        DkImageView view;
        dkImageViewDefaults(&view, image);
        view.mipLevelOffset = i;
        view.mipLevelCount = 1;
        DkImageRect rect = {0, 0, 0, level->width, level->height, 1};
        /* In this deko3d fork, rowLength and imageHeight are byte strides. */
        DkCopyBuf buffer = {dkMemBlockGetGpuAddr(levels[i]), level->pitch, level->size};
        dkCmdBufCopyBufferToImage(context->cmdbuf, &buffer, &view, &rect, 0);
    }
    return 0;
}

/* Keep the guest's full register value for validation even when the native
 * compiler represents the public four-value enum using fewer than 32 bits. */
static int vita_gxm_set_yuv_profile(SceGxmContext *context,unsigned int index,uint32_t profile)
{
    if(!context)return SCE_GXM_ERROR_INVALID_POINTER;
    if(index>=2 || (unsigned)profile>=4)return SCE_GXM_ERROR_INVALID_VALUE;
    if(context->state.in_scene)return SCE_GXM_ERROR_WITHIN_SCENE;
    context->state.yuv_profiles[index]=(uint32_t)profile;
    context->state.dirty.bit.textures=1;
    return 0;
}
EXPORT_FUNC(SceGxm, 0xB32917F0, vita_gxm_set_yuv_profile)

static int upload_texture_descriptors(SceGxmContext *context)
{
    const SceGxmTextureInner *texture;
    VitaMemBlockInfo *tex_block;
    void *tex_data;
    DkSampler sampler;
    DkImageLayoutMaker image_layout_maker;
    DkImageLayout image_layout;
    DkImage image;
    DkImageView image_view;
    DkGpuAddr desc_addr;
    GxmTextureLayout texture_layout;
    GxmTextureMipChain mip_chain;
    int ret;
    bool staged = false;
    struct {
        /* Storage images have a separate shader binding namespace, but share
         * deko's image descriptor table with sampled textures. */
        DkImageDescriptor images[GXM_TEXTURE_BINDING_COUNT + 1];
        DkSamplerDescriptor samplers[GXM_TEXTURE_BINDING_COUNT];
    } descriptors = {0};

    if (context->state.fragment_program->reads_fragment_color) {
        dkImageDescriptorInitialize(&descriptors.images[GXM_TEXTURE_BINDING_COUNT],
            &context->state.render_target->shadow_color_surface.view,true,false);
    }

    for (int i = 0; i < GXM_TEXTURE_BINDING_COUNT; i++) {
        /* Skip inactive slots before reading even their address/format. Bound
         * guest state is retained for a later shader that actually uses it. */
        if (!gxm_texture_usage_active(context->state.used_textures,(unsigned)i)) continue;
        texture = &context->state.textures[i];
        if (!texture->data_addr)
            continue;

        uint64_t phase_start=armGetSystemTick();
        tex_data = gxm_texture_get_data(texture);
        tex_block = SceSysmem_get_vita_memblock_info_for_addr(tex_data);
        if (!tex_block)
            return SCE_GXM_ERROR_INVALID_POINTER;

        ret = gxm_texture_get_mip_chain(texture, &mip_chain);
        if (ret != 0) {
            LOG("Unsupported texture at unit %d: format 0x%08x, type 0x%08x", i,
                (unsigned int)gxm_texture_get_format(texture), gxm_texture_get_type(texture));
            return ret;
        }
        texture_layout = mip_chain.levels[0];
        if(texture_layout.yuv_format) {
            texture_layout.yuv_profile=context->state.yuv_profiles[(texture_layout.yuv_format>>13)&1];
            mip_chain.levels[0]=texture_layout;
        }
        context->timing.texture_lookup+=armGetSystemTick()-phase_start;
        phase_start=armGetSystemTick();

        dkSamplerDefaults(&sampler);
        sampler.wrapMode[0] = gxm_texture_addr_mode_to_dk_wrap_mode(texture->uaddr_mode);
        sampler.wrapMode[1] = gxm_texture_addr_mode_to_dk_wrap_mode(texture->vaddr_mode);
        sampler.minFilter = gxm_texture_filter_to_dk_filter(
            gxm_texture_get_type(texture) == SCE_GXM_TEXTURE_LINEAR_STRIDED
                ? texture->mag_filter : texture->min_filter);
        sampler.magFilter = gxm_texture_filter_to_dk_filter(texture->mag_filter);
        sampler.mipFilter = mip_chain.count == 1 ? DkMipFilter_None :
            (texture->mip_filter ? DkMipFilter_Linear : DkMipFilter_Nearest);
        sampler.lodClampMax = mip_chain.count - 1;
        if (gxm_texture_get_type(texture) != SCE_GXM_TEXTURE_LINEAR_STRIDED) {
            unsigned minimum = texture->lod_min0 | (texture->lod_min1 << 2);
            sampler.lodClampMin = minimum < mip_chain.count ? minimum : mip_chain.count - 1;
            sampler.lodBias = ((float)texture->lod_bias - 31.0f) / 8.0f;
        }
        dkSamplerDescriptorInitialize(&descriptors.samplers[i], &sampler);

        uint32_t offset = dk_memblock_cpu_addr_offset(tex_block->dk_memblock, tex_data);
        if (offset > tex_block->size || mip_chain.source_size > tex_block->size - offset)
            return SCE_GXM_ERROR_INVALID_VALUE;
        context->timing.texture_prepare+=armGetSystemTick()-phase_start;
        phase_start=armGetSystemTick();
        bool cache_hit=gxm_texture_cache_find(&context->texture_cache,&mip_chain,
                tex_data,tex_block->size-offset,&image);
        context->timing.texture_cache+=armGetSystemTick()-phase_start;
        /* Logical source span considered, not measured memory traffic: misses
         * can reject identity before comparing any bytes. */
        context->timing.texture_source_bytes+=mip_chain.source_size;
        phase_start=armGetSystemTick();
        if (cache_hit) {
            /* Immutable cached uploads may be referenced by many pending draws. */
            context->timing.texture_cache_hits++;
            staged = true;
        } else if (mip_chain.count > 1 || texture_layout.block_bytes) {
            DkMemBlock image_block;
            ret = upload_texture_mip_chain(context, &mip_chain, tex_data,
                tex_block->size - offset, &image, &image_block);
            if (ret) return ret;
            context->timing.texture_uploads++;
            gxm_texture_cache_store(&context->texture_cache,&context->texture_staging,
                image_block,&mip_chain,tex_data,tex_block->size-offset,&image);
            staged = true;
        } else {
            dkImageLayoutMakerDefaults(&image_layout_maker, g_dk_device);
            image_layout_maker.flags = DkImageFlags_PitchLinear;
            image_layout_maker.type = DkImageType_2D;
            image_layout_maker.format = texture_layout.format;
            image_layout_maker.dimensions[0] = texture_layout.width;
            image_layout_maker.dimensions[1] = texture_layout.height;
            image_layout_maker.pitchStride = texture_layout.pitch;
            dkImageLayoutInitialize(&image_layout, &image_layout_maker);

            DkMemBlock image_block = tex_block->dk_memblock;
            bool uploaded=false;
            const uint32_t source_available=tex_block->size-offset;
            const uint32_t type = gxm_texture_get_type(texture);
            if (texture_layout.yuv_format || texture_layout.gamma_expand ||
                (type != SCE_GXM_TEXTURE_LINEAR && type != SCE_GXM_TEXTURE_LINEAR_STRIDED) ||
                texture_layout.pitch != texture_layout.source_pitch ||
                offset % dkImageLayoutGetAlignment(&image_layout) != 0) {
                ret = gxm_texture_stage_pooled(g_dk_device, &context->texture_staging,
                                         &context->staging_pool, &texture_layout,
                                         tex_data, tex_block->size - offset, &image_block);
                if (ret != 0)
                    return ret;
                context->timing.texture_uploads++;
                offset = 0;
                staged = true;
                uploaded=true;
            } else if (dkImageLayoutGetSize(&image_layout) > tex_block->size - offset) {
                return SCE_GXM_ERROR_INVALID_VALUE;
            }
            dkImageInitialize(&image, &image_layout, image_block, offset);
            if (uploaded)
                gxm_texture_cache_store(&context->texture_cache,&context->texture_staging,
                    image_block,&mip_chain,tex_data,source_available,&image);
        }
        dkImageViewDefaults(&image_view, &image);
        memcpy(image_view.swizzle, texture_layout.swizzle, sizeof(image_view.swizzle));
        dkImageDescriptorInitialize(&descriptors.images[i], &image_view, false, false);
        /* Preserve the translator's vertex binding offset (16..31). */
        const bool vertex = i >= SCE_GXM_MAX_TEXTURE_UNITS;
        dkCmdBufBindTexture(context->cmdbuf,
            vertex ? DkStage_Vertex : DkStage_Fragment,
            gxm_texture_binding_index(vertex, i % SCE_GXM_MAX_TEXTURE_UNITS),
            dkMakeTextureHandle(i, i));
        context->timing.texture_prepare+=armGetSystemTick()-phase_start;
    }

    /* Each recorded update owns immutable descriptor storage until scene
     * retirement. Reusing one table could change pending draws' textures. */
    DkMemBlock descriptor_block;
    uint64_t descriptor_start=armGetSystemTick();
    ret = gxm_texture_stage_data_pooled(g_dk_device, &context->texture_staging,
                                  &context->staging_pool,
                                  &descriptors, sizeof(descriptors), &descriptor_block);
    if (ret) return ret;
    dkCmdBufBarrier(context->cmdbuf, DkBarrier_Full,
                      DkInvalidateFlags_Descriptors | DkInvalidateFlags_L2Cache |
                      (staged ? DkInvalidateFlags_Image : 0));
    desc_addr = dkMemBlockGetGpuAddr(descriptor_block);
    dkCmdBufBindImageDescriptorSet(context->cmdbuf, desc_addr, GXM_TEXTURE_BINDING_COUNT + 1);
    dkCmdBufBindSamplerDescriptorSet(
        context->cmdbuf, desc_addr + (GXM_TEXTURE_BINDING_COUNT + 1) * sizeof(DkImageDescriptor),
        GXM_TEXTURE_BINDING_COUNT);
    if (context->state.fragment_program->reads_fragment_color)
        dkCmdBufBindImage(context->cmdbuf,DkStage_Fragment,0,
                          dkMakeImageHandle(GXM_TEXTURE_BINDING_COUNT));
    context->timing.texture_descriptors+=armGetSystemTick()-descriptor_start;
    return 0;
}

EXPORT(SceGxm, 0xC68015E4, int, sceGxmSetVertexUniformBuffer, SceGxmContext *context,
       unsigned int bufferIndex, const void *bufferData)
{
    if (!context || !bufferData) return SCE_GXM_ERROR_INVALID_POINTER;
    if (bufferIndex >= SCE_GXM_MAX_UNIFORM_BUFFERS) return SCE_GXM_ERROR_INVALID_VALUE;
    context->state.vertex_uniform_buffers[bufferIndex] = bufferData;
    return 0;
}

EXPORT(SceGxm, 0xEA0FC310, int, sceGxmSetFragmentUniformBuffer, SceGxmContext *context,
       unsigned int bufferIndex, const void *bufferData)
{
    if (!context || !bufferData) return SCE_GXM_ERROR_INVALID_POINTER;
    if (bufferIndex >= SCE_GXM_MAX_UNIFORM_BUFFERS) return SCE_GXM_ERROR_INVALID_VALUE;
    context->state.fragment_uniform_buffers[bufferIndex] = bufferData;
    return 0;
}

static int stage_uniforms(SceGxmContext *context, DkStage stage,
                          const GxmUniformLayout *layout, const void *default_buffer,
                          const void *const named_buffers[SCE_GXM_MAX_UNIFORM_BUFFERS],DkMemBlock *captured)
{
    GxmUniformSource sources[GXM_UNIFORM_LAYOUT_SLOTS] = {0};
    for (unsigned i = 0; i < GXM_UNIFORM_LAYOUT_SLOTS; ++i) {
        if (!layout->bytes[i]) continue;
        const void *data = i ? named_buffers[i - 1] : default_buffer;
        if (!data) return SCE_GXM_ERROR_INVALID_POINTER;
        VitaMemBlockInfo *block = SceSysmem_get_vita_memblock_info_for_addr(data);
        if (!block) return SCE_GXM_ERROR_INVALID_VALUE;
        uintptr_t offset = (uintptr_t)data - (uintptr_t)block->base;
        if (offset >= block->size || layout->bytes[i] > block->size - offset)
            return SCE_GXM_ERROR_INVALID_VALUE;
        void *cpu = dkMemBlockGetCpuAddr(block->dk_memblock);
        if (!cpu) return SCE_GXM_ERROR_INVALID_POINTER;
        sources[i] = (GxmUniformSource){(const char *)cpu + offset, block->size - offset};
    }
    DkMemBlock snapshot;
    int ret = gxm_uniform_stage_pooled(g_dk_device, &context->uniform_staging,
        &context->staging_pool, layout, sources, &snapshot);
    if (ret) return ret;
    dkCmdBufBindStorageBuffer(context->cmdbuf, stage, stage == DkStage_Vertex ? 0 : 1,
                              snapshot ? dkMemBlockGetGpuAddr(snapshot) : 0, layout->size);
    *captured=snapshot;
    return 0;
}

static int context_flush_dirty_state(SceGxmContext *context,DkMemBlock snapshots[2])
{
    if (context->state.dirty.bit.viewport)
        set_vita3k_gxm_uniform_blocks(context,
            context->state.color_surface ? context->state.color_surface->width :
                                           context->state.render_target->params.width,
            context->state.color_surface ? context->state.color_surface->height :
                                           context->state.render_target->params.height);
    const DkShader *shaders[2];
    const SceGxmVertexProgram *vertex_program = context->state.vertex_program;
    const SceGxmFragmentProgram *fragment_program = context->state.fragment_program;
    const SceGxmVertexStream *streams = vertex_program->streams;
    DkVtxBufferState vertex_buffer_state[SCE_GXM_MAX_VERTEX_STREAMS];
    uint32_t i, shader_count = 0, shader_stage_mask = 0;

    if (context->state.dirty.bit.vertex_streams || context->state.dirty.bit.vertex_shader) {
        const uint32_t used_streams = vertex_program->used_streams;
        for (i = 0; i < vertex_program->streamCount; ++i) {
            if (!(used_streams & (1U << i)))
                continue;
            const void *data = context->state.vertex_streams[i];
            if (!data)
                return SCE_GXM_ERROR_INVALID_POINTER;
            VitaMemBlockInfo *block = SceSysmem_get_vita_memblock_info_for_addr(data);
            if (!block)
                return SCE_GXM_ERROR_INVALID_VALUE;
            uintptr_t offset = (uintptr_t)data - (uintptr_t)block->base;
            dkCmdBufBindVtxBuffer(context->cmdbuf, i,
                                  dkMemBlockGetGpuAddr(block->dk_memblock) + offset,
                                  block->size - offset);
        }
    }

    if (context->state.dirty.bit.vertex_shader && vertex_program) {
        for (i = 0; i < vertex_program->streamCount; i++) {
            vertex_buffer_state[i].stride = streams[i].stride;
            uint32_t divisor;
            int ret = gxm_stream_divisor((SceGxmIndexSource)streams[i].indexSource, &divisor);
            if (ret != 0)
                return ret;
            vertex_buffer_state[i].divisor = divisor;
        }

        dkCmdBufBindVtxAttribState(context->cmdbuf, vertex_program->dk_attributes,
                                   SCE_GXM_MAX_VERTEX_ATTRIBUTES);
        dkCmdBufBindVtxBufferState(context->cmdbuf, vertex_buffer_state,
                                   vertex_program->streamCount);
    }

    if (context->state.dirty.bit.vertex_shader || context->state.dirty.bit.fragment_shader) {
        if (vertex_program) {
            shaders[shader_count++] = &vertex_program->dk_shader;
            shader_stage_mask |= DkStageFlag_Vertex;
        }
        if (fragment_program) {
            shaders[shader_count++] = &fragment_program->dk_shader;
            shader_stage_mask |= DkStageFlag_Fragment;
        }

        /* Always replaces the entire shader pipeline. Unspecified stages are disabled. */
        dkCmdBufBindShaders(context->cmdbuf, shader_stage_mask, shaders, shader_count);
    }

    if (context->state.dirty.bit.depth_stencil) {
        DkDepthStencilState effective = context->state.depth_stencil;
        if (!context->state.two_sided_mode) {
            effective.stencilBackFailOp = effective.stencilFrontFailOp;
            effective.stencilBackDepthFailOp = effective.stencilFrontDepthFailOp;
            effective.stencilBackPassOp = effective.stencilFrontPassOp;
            effective.stencilBackCompareOp = effective.stencilFrontCompareOp;
        }
        if (!context->state.ds_surface ||
            !sceGxmDepthStencilSurfaceIsEnabled(context->state.ds_surface)) {
            effective.depthTestEnable = false;
            effective.depthWriteEnable = false;
            effective.stencilTestEnable = false;
        }
        dkCmdBufBindDepthStencilState(context->cmdbuf, &effective);
    }

    if (context->state.dirty.bit.rasterizer) {
        DkRasterizerState effective = gxm_effective_rasterizer(&context->state.rasterizer,
                                                              context->state.two_sided_mode);
        dkCmdBufBindRasterizerState(context->cmdbuf, &effective);
    }

    if (context->state.dirty.bit.point_line_width) {
        /* Width is an unsigned pixel count, not an IEEE float argument. Native
         * point/line widths are global; separate back-face widths remain
         * unsupported, as in the pinned reference renderer. */
        float width = (float)context->state.front_point_line_width;
        dkCmdBufSetPointSize(context->cmdbuf, width);
        dkCmdBufSetLineWidth(context->cmdbuf, width);
    }

    if (context->state.dirty.bit.front_stencil) {
        dkCmdBufSetStencil(context->cmdbuf, DkFace_Front, context->state.front_stencil.write_mask,
                           context->state.front_stencil.ref,
                           context->state.front_stencil.compare_mask);
    }

    if (context->state.dirty.bit.back_stencil) {
        if (context->state.two_sided_mode)
            dkCmdBufSetStencil(context->cmdbuf, DkFace_Back, context->state.back_stencil.write_mask,
                               context->state.back_stencil.ref,
                               context->state.back_stencil.compare_mask);
        else
            dkCmdBufSetStencil(context->cmdbuf, DkFace_Back, context->state.front_stencil.write_mask,
                               context->state.front_stencil.ref,
                               context->state.front_stencil.compare_mask);
    }

    if (context->state.dirty.bit.color_write) {
        DkColorWriteState effective = context->state.color_write;
        bool color_enabled;
        gxm_fragment_control_uniform(&context->state.fragment_control,
                                     context->state.two_sided_mode, &color_enabled);
        if (!color_enabled || !gxm_color_surface_enabled(context->state.color_surface))
            dkColorWriteStateSetMask(&effective, 0, 0);
        dkCmdBufBindColorWriteState(context->cmdbuf, &effective);
    }

    if (context->state.dirty.bit.blend) {
        dkCmdBufBindColorState(context->cmdbuf, &context->state.color);
        dkCmdBufBindBlendStates(context->cmdbuf, 0, &context->state.blend, 1);
    }

    if (context->state.dirty.bit.textures) {
        uint64_t texture_start=armGetSystemTick();
        int ret = upload_texture_descriptors(context);
        context->timing.textures+=armGetSystemTick()-texture_start;
        context->timing.texture_batches++;
        if (ret != 0)
            return ret;
    }

    /* Snapshot at every draw: callers may modify a buffer without rebinding it.
     * Distinct storage also protects queued draws when guest ringbuffers wrap. */
    uint64_t uniform_start=armGetSystemTick();
    int ret = stage_uniforms(context, DkStage_Vertex, &vertex_program->uniform_layout,
                             context->state.vertex_default_uniform.cpu_addr,
                             context->state.vertex_uniform_buffers,&snapshots[0]);
    if (ret) return ret;
    ret = stage_uniforms(context, DkStage_Fragment, &fragment_program->uniform_layout,
                         context->state.fragment_default_uniform.cpu_addr,
                         context->state.fragment_uniform_buffers,&snapshots[1]);
    context->timing.uniforms+=armGetSystemTick()-uniform_start;
    if (ret) return ret;
    context->state.vertex_default_uniform.allocated = false;
    context->state.fragment_default_uniform.allocated = false;

    /* We have flushed all the dirty state */
    context->state.dirty.raw = 0;
    return 0;
}

static GxmColorCapturePending *capture_color_snapshot(SceGxmContext *context,
    const GxmDrawCaptureColor *ticket)
{
    uint64_t phase_bytes=(uint64_t)ticket->bytes+DK_MEMBLOCK_ALIGNMENT-1U;
    phase_bytes&=~((uint64_t)DK_MEMBLOCK_ALIGNMENT-1U);
    if (!ticket->bytes || (ticket->phases!=1 && ticket->phases!=3) ||
        phase_bytes>UINT32_MAX || (ticket->phases==3 && phase_bytes>UINT32_MAX/2U)) {
        LOG("GXM_DRAW_COLOR_CAPTURE epoch=%016" PRIx64 " index=%u scratch=size-invalid",
            ticket->epoch,ticket->index);
        return NULL;
    }
    uint64_t allocation_bytes=phase_bytes*(ticket->phases==3?2U:1U);
    GxmColorCapturePending *pending=calloc(1,sizeof(*pending));
    if (!pending) {
        LOG("GXM_DRAW_COLOR_CAPTURE epoch=%016" PRIx64 " index=%u scratch=allocation-failed",
            ticket->epoch,ticket->index);
        return NULL;
    }
    DkMemBlockMaker maker;
    dkMemBlockMakerDefaults(&maker,g_dk_device,(uint32_t)allocation_bytes);
    maker.flags=DkMemBlockFlags_CpuUncached|DkMemBlockFlags_GpuCached;
    pending->block=dkMemBlockCreate(&maker);
    if (!pending->block) {
        free(pending);
        LOG("GXM_DRAW_COLOR_CAPTURE epoch=%016" PRIx64 " index=%u scratch=allocation-failed",
            ticket->epoch,ticket->index);
        return NULL;
    }
    void *cpu=dkMemBlockGetCpuAddr(pending->block);
    DkGpuAddr gpu=dkMemBlockGetGpuAddr(pending->block);
    if (!cpu || gpu==DK_GPU_ADDR_INVALID) {
        dkMemBlockDestroy(pending->block);free(pending);
        LOG("GXM_DRAW_COLOR_CAPTURE epoch=%016" PRIx64 " index=%u scratch=invalid-address",
            ticket->epoch,ticket->index);
        return NULL;
    }
    pending->ticket=*ticket;
    pending->allocation_size=(uint32_t)allocation_bytes;
    pending->after_offset=ticket->phases==3?(uint32_t)phase_bytes:0;
    color_capture_add_pending(context,pending);

    DkCopyBuf copy={.addr=gpu,.rowLength=ticket->pitch,.imageHeight=ticket->bytes};
    DkImageRect rect={.width=ticket->width,.height=ticket->height,.depth=1};
    const dk_surface_t *surface=&context->state.render_target->shadow_color_surface;
    dkCmdBufBarrier(context->cmdbuf,DkBarrier_Full,DkInvalidateFlags_Image);
    dkCmdBufCopyImageToBuffer(context->cmdbuf,&surface->view,&rect,&copy,0);
    dkCmdBufBarrier(context->cmdbuf,DkBarrier_Full,0);
    return pending;
}

static void capture_color_after_snapshot(SceGxmContext *context,
                                          GxmColorCapturePending *pending)
{
    if(!pending || pending->ticket.phases!=3 || !pending->block ||
       pending->after_offset>pending->allocation_size ||
       pending->ticket.bytes>pending->allocation_size-pending->after_offset)return;
    DkGpuAddr gpu=dkMemBlockGetGpuAddr(pending->block);
    if(gpu==DK_GPU_ADDR_INVALID || pending->after_offset>UINT64_MAX-gpu)return;
    DkCopyBuf copy={.addr=gpu+pending->after_offset,.rowLength=pending->ticket.pitch,
                    .imageHeight=pending->ticket.bytes};
    DkImageRect rect={.width=pending->ticket.width,.height=pending->ticket.height,.depth=1};
    const dk_surface_t *surface=&context->state.render_target->shadow_color_surface;
    dkCmdBufBarrier(context->cmdbuf,DkBarrier_Full,DkInvalidateFlags_Image);
    dkCmdBufCopyImageToBuffer(context->cmdbuf,&surface->view,&rect,&copy,0);
    dkCmdBufBarrier(context->cmdbuf,DkBarrier_Full,0);
    pending->after_queued=true;
}

static GxmColorCapturePending *capture_draw_state(SceGxmContext *context,const uint32_t call[5],
    const DkMemBlock snapshots[2],const DkScissor *scissors,unsigned scissor_count,
    const void *index_data)
{
    if(!gxm_draw_capture_active() || scissor_count>4)return NULL;
    GxmDrawCaptureState s={0};
    const SceGxmVertexProgram *vp=context->state.vertex_program;
    const SceGxmFragmentProgram *fp=context->state.fragment_program;
    s.context=(uintptr_t)context;s.target=(uintptr_t)context->state.render_target;
    s.vertex_program=(uintptr_t)vp->program;s.fragment_program=(uintptr_t)fp->program;
    memcpy(s.vertex_identity,vp->captured_identity,sizeof(s.vertex_identity));
    memcpy(s.fragment_identity,fp->captured_identity,sizeof(s.fragment_identity));
    const SceGxmBlendInfo *b=&fp->blendInfo;
    uint32_t blend[]={b->colorMask,b->colorFunc,b->alphaFunc,b->colorSrc,b->colorDst,b->alphaSrc,b->alphaDst};
    memcpy(s.blend,blend,sizeof(blend));s.blend_enabled=fp->blend.enabled;
    const DkBlendState *n=&context->state.blend;
    uint32_t native[]={n->colorBlendOp,n->alphaBlendOp,n->srcColorBlendFactor,n->dstColorBlendFactor,n->srcAlphaBlendFactor,n->dstAlphaBlendFactor};
    memcpy(s.native_blend,native,sizeof(native));
#define COPY_NATIVE(member,source,index) \
    static_assert(sizeof(context->state.source)<=sizeof(s.member),"Capture SDK state buffer too small"); \
    memcpy(s.member,&context->state.source,sizeof(context->state.source));s.native_sizes[index]=sizeof(context->state.source)
    COPY_NATIVE(native_color,color,0);COPY_NATIVE(native_color_write,color_write,1);
    COPY_NATIVE(native_depth,depth_stencil,2);COPY_NATIVE(native_rasterizer,rasterizer,3);
#undef COPY_NATIVE
    const GxmViewportState *v=&context->state.viewport;
    float values[]={v->x_offset,v->x_scale,v->y_offset,v->y_scale,v->z_offset,v->z_scale};
    memcpy(s.viewport,values,sizeof(values));
    s.viewport_flags=(unsigned)v->configured|((unsigned)v->disabled<<1)|
        ((unsigned)gxm_color_surface_enabled(context->state.color_surface)<<2);
    s.width=context->state.color_surface?context->state.color_surface->width:context->state.render_target->params.width;
    s.height=context->state.color_surface?context->state.color_surface->height:context->state.render_target->params.height;
    s.front_disabled=context->state.fragment_control.front_disabled;s.back_disabled=context->state.fragment_control.back_disabled;
    s.two_sided=context->state.two_sided_mode;s.used_textures=context->state.used_textures;
    s.expected_textures=((uint32_t)vp->texture_mask<<16)|fp->texture_mask;
    for(unsigned i=0;i<32;++i)if((s.used_textures|s.expected_textures)&(1U<<i)) {
        memcpy(s.textures[i],&context->state.textures[i],sizeof(s.textures[i]));
        GxmTextureMipChain chain={0};int status=gxm_texture_get_mip_chain(&context->state.textures[i],&chain);
        s.texture_layouts[i][0]=(uint32_t)status;
        if(!status && chain.count) {
            const GxmTextureLayout *l=&chain.levels[0];
            uint32_t layout[]={0,l->format,l->swizzle[0],l->swizzle[1],l->swizzle[2],l->swizzle[3],l->width,l->height,chain.source_size,chain.count};
            memcpy(s.texture_layouts[i],layout,sizeof(layout));
        }
    }
    memcpy(s.yuv_profiles,context->state.yuv_profiles,sizeof(s.yuv_profiles));s.stream_count=vp->streamCount;
    for(unsigned i=0;i<vp->streamCount && i<16;++i){s.strides[i]=vp->streams[i].stride;s.index_sources[i]=vp->streams[i].indexSource;}
    s.scissor_count=scissor_count;
    for(unsigned i=0;i<scissor_count;++i){uint32_t rect[]={scissors[i].x,scissors[i].y,scissors[i].width,scissors[i].height};memcpy(s.scissors[i],rect,sizeof(rect));}
    s.vertex_layout=vp->uniform_layout;s.fragment_layout=fp->uniform_layout;
    GxmDrawCaptureInput inputs[51];unsigned count=0;
    for(unsigned i=0;i<vp->streamCount && i<16;++i)if(vp->used_streams&(1U<<i)) {
        const void *data=context->state.vertex_streams[i];
        VitaMemBlockInfo *block=SceSysmem_get_vita_memblock_info_for_addr(data);
        if(!block || (uintptr_t)data<(uintptr_t)block->base)continue;
        uintptr_t offset=(uintptr_t)data-(uintptr_t)block->base;
        if(offset>=block->size)continue;
        inputs[count++]=(GxmDrawCaptureInput){1,i,block->size-offset,data};
    }
    VitaMemBlockInfo *ib=SceSysmem_get_vita_memblock_info_for_addr(index_data);
    uint64_t index_bytes=(uint64_t)call[2]*(call[1]==SCE_GXM_INDEX_FORMAT_U16?2U:4U);
    if(ib && (uintptr_t)index_data>=(uintptr_t)ib->base) {
        uintptr_t offset=(uintptr_t)index_data-(uintptr_t)ib->base;
        if(offset<=ib->size && index_bytes<=ib->size-offset)
            inputs[count++]=(GxmDrawCaptureInput){2,0,(uint32_t)index_bytes,index_data};
    }
    /* Reconstruct the exact pushed values; CPU reads of their GPU-updated
     * memory blocks can still contain a previous draw's contents. */
    GXMRenderVertUniformBlock vert;DkViewport viewport;
    gxm_viewport_translate(&context->state.viewport,s.width,s.height,&viewport,&vert);
    bool color_enabled;
    GXMRenderFragUniformBlock frag=gxm_fragment_control_uniform(&context->state.fragment_control,
        context->state.two_sided_mode,&color_enabled);
    frag.color_surface_gamma=gxm_fragment_color_surface_gamma(
        gxm_color_surface_enabled(context->state.color_surface),
        context->state.color_surface ? context->state.color_surface->gamma : 0U);
    inputs[count++]=(GxmDrawCaptureInput){3,2,sizeof(vert),&vert};
    inputs[count++]=(GxmDrawCaptureInput){4,3,sizeof(frag),&frag};
    for(unsigned i=0;i<32;++i)if((s.used_textures|s.expected_textures)&(1U<<i)) {
        const SceGxmTextureInner *texture=&context->state.textures[i];
        if(!texture->data_addr || s.texture_layouts[i][0] || !s.texture_layouts[i][8])continue;
        const void *data=gxm_texture_get_data(texture);
        VitaMemBlockInfo *block=SceSysmem_get_vita_memblock_info_for_addr(data);
        if(!block || (uintptr_t)data<(uintptr_t)block->base)continue;
        uintptr_t offset=(uintptr_t)data-(uintptr_t)block->base;
        uint32_t size=s.texture_layouts[i][8];
        if(offset>block->size || size>block->size-offset)continue;
        inputs[count++]=(GxmDrawCaptureInput){5,i,size,data};
    }
    const void *vertex=snapshots[0]?dkMemBlockGetCpuAddr(snapshots[0]):NULL;
    const void *fragment=snapshots[1]?dkMemBlockGetCpuAddr(snapshots[1]):NULL;
    const dk_surface_t *shadow=&context->state.render_target->shadow_color_surface;
    uint32_t gamma=gxm_color_surface_enabled(context->state.color_surface)?
        context->state.color_surface->gamma:0U;
    bool dimensions_supported=s.width && s.height && s.width<=4096U && s.height<=4096U;
    uint64_t row_bytes=(uint64_t)s.width*4U;
    uint64_t payload_bytes=dimensions_supported?row_bytes*s.height:0U;
    uint64_t allocation_bytes=payload_bytes;
    bool color_supported=shadow->memblock && shadow->ms_mode==DkMsMode_1x &&
        (shadow->view.format==DkImageFormat_None ||
         shadow->view.format==DkImageFormat_RGBA8_Unorm) &&
        s.width==shadow->width && s.height==shadow->height && dimensions_supported &&
        gamma<=1U && row_bytes<=UINT32_MAX &&
        !(row_bytes&63U) && payload_bytes<=UINT32_MAX-(DK_MEMBLOCK_ALIGNMENT-1U);
    if (color_supported) {
        allocation_bytes=(payload_bytes+DK_MEMBLOCK_ALIGNMENT-1U)&
            ~((uint64_t)DK_MEMBLOCK_ALIGNMENT-1U);
        color_supported=allocation_bytes<=UINT32_MAX;
    }
    if (color_supported) {
        /* The owned shadow image is RGBA8_Unorm. The capture sidecar retains
         * supported GXM gamma modes 0/1 as metadata. */
        GxmDrawCaptureColor ticket;
        if (gxm_draw_capture_record_inputs_color(&s,call,vertex,s.vertex_layout.size,
                fragment,s.fragment_layout.size,inputs,count,(uint32_t)row_bytes,1U,gamma,
                (uint32_t)allocation_bytes,&ticket)) {
            if (ticket.width==s.width && ticket.height==s.height &&
                ticket.pitch==(uint32_t)row_bytes && ticket.format==1U &&
                ticket.gamma==gamma && ticket.bytes==(uint32_t)payload_bytes)
                return capture_color_snapshot(context,&ticket);
            else
                LOG("GXM_DRAW_COLOR_CAPTURE ticket metadata mismatch; leaving color sidecar absent");
        }
    } else {
        gxm_draw_capture_record_inputs(&s,call,vertex,s.vertex_layout.size,fragment,
            s.fragment_layout.size,inputs,count);
    }
    return NULL;
}
static int draw_indexed(SceGxmContext *context, SceGxmPrimitiveType primType,
                        SceGxmIndexFormat indexType, const void *indexData,
                        unsigned int indexCount, unsigned int instances)
{
    VitaMemBlockInfo *index_block;
    uint32_t index_offset;
    DkPrimitive primitive;
    int ret;

    LOG_DEBUG("sceGxmDraw: primType: 0x%x, indexCount: %d", primType, indexCount);

    if (!context || !indexData)
        return SCE_GXM_ERROR_INVALID_POINTER;
    if (!context->state.in_scene)
        return SCE_GXM_ERROR_NOT_WITHIN_SCENE;
    if (!context->state.vertex_program || !context->state.fragment_program)
        return SCE_GXM_ERROR_NULL_PROGRAM;

    /* 16-bit stream index sources wrap at 65536. Native divisor fetches do
     * not wrap; reject that case until a wrapping fetch path is implemented. */
    const SceGxmVertexProgram *program = context->state.vertex_program;
    for (unsigned int i = 0; i < program->streamCount; ++i) {
        if (program->streams[i].indexSource == SCE_GXM_INDEX_SOURCE_INSTANCE_16BIT &&
            instances > 65536)
            return SCE_GXM_ERROR_INVALID_VALUE;
    }

    ret = gxm_translate_primitive(primType, &primitive);
    if (ret != 0)
        return ret;

    index_block = SceSysmem_get_vita_memblock_info_for_addr(indexData);
    if (!index_block)
        return SCE_GXM_ERROR_INVALID_VALUE;

    ret = gxm_validate_index_range(indexType, (uintptr_t)indexData,
                                  (uintptr_t)index_block->base, index_block->size,
                                  indexCount, &index_offset);
    if (ret != 0)
        return ret;

    const bool framebuffer_read = context->state.fragment_program->reads_fragment_color;
    GxmOrderedDrawPlan ordered = {0};
    DkGpuAddr index_address = dkMemBlockGetGpuAddr(index_block->dk_memblock) + index_offset;
    DkIdxFormat native_index_type = gxm_to_dk_idx_format(indexType);
    if (framebuffer_read) {
        /* Multisample fetch needs sample-aware shader variants and storage;
         * an image2D view of a multisample attachment is not equivalent. */
        if (context->state.render_target->shadow_color_surface.ms_mode != DkMsMode_1x)
            return SCE_GXM_ERROR_UNSUPPORTED;
        ret = gxm_ordered_draw_plan(primType,indexCount,&ordered);
        if (ret) return ret;
        /* Point/line polygon modes can emit several fragments for the same
         * pixel from one triangle. Splitting only triangle primitives cannot
         * order those fragments; they need their own backend path. */
        DkRasterizerState rasterizer = gxm_effective_rasterizer(&context->state.rasterizer,
                                                               context->state.two_sided_mode);
        if (ordered.vertices == 3 &&
            (rasterizer.polygonModeFront != DkPolygonMode_Fill ||
             rasterizer.polygonModeBack != DkPolygonMode_Fill))
            return SCE_GXM_ERROR_UNSUPPORTED;
        if (ordered.expand && ordered.primitives && instances) {
            uint64_t bytes = (uint64_t)ordered.expanded_indices * sizeof(uint32_t);
            if (bytes > UINT32_MAX) return SCE_GXM_ERROR_OUT_OF_MEMORY;
            uint32_t *expanded = malloc((size_t)bytes);
            if (!expanded) return SCE_GXM_ERROR_OUT_OF_MEMORY;
            ret = gxm_ordered_draw_expand(&ordered,primType,indexType,indexData,indexCount,
                                           expanded,(size_t)bytes);
            DkMemBlock block = NULL;
            if (!ret) ret = gxm_texture_stage_data_pooled(g_dk_device,&context->texture_staging,
                &context->staging_pool,expanded,(uint32_t)bytes,&block);
            free(expanded);
            if (ret) return ret;
            index_address = dkMemBlockGetGpuAddr(block);
            native_index_type = DkIdxFormat_Uint32;
            primitive = DkPrimitive_Triangles;
        }
    }

    DkMemBlock snapshots[2]={0};uint32_t dirty=context->state.dirty.raw;
    ret = context_flush_dirty_state(context,snapshots);
    if (ret != 0)
        return ret;

    dkCmdBufBindIdxBuffer(context->cmdbuf,native_index_type,index_address);
    DkScissor scissors[4];
    unsigned scissor_count = gxm_region_clip_scissors(&context->state.region_clip,
        context->state.render_target->params.width, context->state.render_target->params.height,
        scissors);
    GxmColorCapturePending *capture_pending=NULL;
    bool will_draw=scissor_count && (!framebuffer_read || (ordered.primitives && instances));
    if (will_draw) {
        const uint32_t call[]={primType,indexType,indexCount,instances,dirty};
        capture_pending=capture_draw_state(context,call,snapshots,scissors,scissor_count,indexData);
    }
    if (framebuffer_read) {
        /* No interlock exists in the pinned compiler. Finish preceding work
         * before reading the attachment, then serialize each primitive and
         * instance, including overlap within one guest draw. Scissors are
         * disjoint, so their pieces can share one completion barrier. */
        dkCmdBufBarrier(context->cmdbuf,DkBarrier_Primitives,
                        DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
        for (uint32_t instance = 0; instance < instances; ++instance) {
            for (uint32_t p = 0; p < ordered.primitives; ++p) {
                for (unsigned i = 0; i < scissor_count; ++i) {
                    dkCmdBufSetScissors(context->cmdbuf,0,&scissors[i],1);
                    dkCmdBufDrawIndexed(context->cmdbuf,primitive,ordered.vertices,1,
                                         p * ordered.vertices,0,instance);
                }
                if (scissor_count) {
                    dkCmdBufBarrier(context->cmdbuf,DkBarrier_Primitives,DkInvalidateFlags_Image);
                    context->timing.framebuffer_primitives++;
                }
            }
        }
    } else {
        for (unsigned i = 0; i < scissor_count; ++i) {
            dkCmdBufSetScissors(context->cmdbuf, 0, &scissors[i], 1);
            dkCmdBufDrawIndexed(context->cmdbuf, primitive, indexCount, instances, 0, 0, 0);
        }
    }
    if(capture_pending && capture_pending->ticket.phases==3)
        capture_color_after_snapshot(context,capture_pending);
    context->timing.draws++;

    return 0;
}

EXPORT(SceGxm, 0xBC059AFC, int, sceGxmDraw, SceGxmContext *context, SceGxmPrimitiveType primType,
       SceGxmIndexFormat indexType, const void *indexData, unsigned int indexCount)
{
    return draw_indexed(context, primType, indexType, indexData, indexCount, 1);
}

EXPORT(SceGxm, 0x14C4E7D3, int, sceGxmDrawInstanced, SceGxmContext *context,
       SceGxmPrimitiveType primType, SceGxmIndexFormat indexType, const void *indexData,
       unsigned int indexCount, unsigned int indexWrap)
{
    uint32_t indices, instances;
    int ret = gxm_instanced_counts(indexCount, indexWrap, &indices, &instances);
    if (ret != 0) return ret;
    return draw_indexed(context, primType, indexType, indexData, indices, instances);
}

EXPORT(SceGxm, 0xC61E34FC, int, sceGxmMapMemory, void *base, SceSize size,
       SceGxmMemoryAttribFlags attr)
{
    VitaMemBlockInfo *block;

    /* By default, SceSysmem maps all the allocated blocks to the GPU.
     * Here we just check if it exists */
    block = SceSysmem_get_vita_memblock_info_for_addr(base);
    if (!block)
        return SCE_GXM_ERROR_INVALID_POINTER;

    return 0;
}

EXPORT(SceGxm, 0x828C68E8, int, sceGxmUnmapMemory, void *base)
{
    VitaMemBlockInfo *block = SceSysmem_get_vita_memblock_info_for_addr(base);
    if (!block)
        return SCE_GXM_ERROR_INVALID_POINTER;

    return 0;
}

EXPORT(SceGxm, 0xFA437510, int, sceGxmMapVertexUsseMemory, void *base, SceSize size,
       unsigned int *offset)
{
    return 0;
}

EXPORT(SceGxm, 0x099134F5, int, sceGxmUnmapVertexUsseMemory, void *base)
{
    return 0;
}

EXPORT(SceGxm, 0x008402C6, int, sceGxmMapFragmentUsseMemory, void *base, SceSize size,
       unsigned int *offset)
{
    return 0;
}

EXPORT(SceGxm, 0x80CCEDBB, int, sceGxmUnmapFragmentUsseMemor, void *base)
{
    return 0;
}

DECLARE_LIBRARY(SceGxm, 0xf76b66bd);

int SceGxm_init(DkDevice dk_device)
{
    g_dk_device = dk_device;

    return 0;
}

int SceGxm_finish(void)
{
    return g_gxm_initialized ? sceGxmTerminate() : 0;
}

EXPORT(SceGxm, 0xBC52320E, const SceGxmProgram *, sceGxmVertexProgramGetProgram,
       const SceGxmVertexProgram *program)
{
    return program ? program->program : NULL;
}

EXPORT(SceGxm, 0xE0E3B3F8, const SceGxmProgram *, sceGxmFragmentProgramGetProgram,
       const SceGxmFragmentProgram *program)
{
    return program ? program->program : NULL;
}
