#include "config.h"

#include <arpa/inet.h>
#include <assert.h>
#include <deko3d.h>
#include <elf.h>
#include <errno.h>
#include <inttypes.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>
#include <switch.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>

#include "load_process.h"
#include "launch_mode.h"
#include "load_module_paths.h"
#include "load_retry.h"
#include "load_preflight.h"
#include <limits.h>
#include "log.h"
#include "module.h"
#include "netlog.h"
#include "host_control.h"
#include "cache_stream_probe.h"
#include "gxm/cache_async.h"
#include "gxm/cache_async_probe.h"
#include "uam_output_probe.h"
#include "gxm/shader_math_probe.h"
#include "netcheck_dialog.h"
#include "thread_probe.h"
#include "media_probe.h"

#include "modules/SceCtrl.h"
#include "modules/SceCodecEngine.h"
#include "modules/SceNet.h"
#include "modules/SceAppUtil.h"
#include "modules/SceNpTrophy.h"
#include "modules/SceNgs.h"
#include "modules/SceAudioInOut.h"
#include "modules/SceAudiodec.h"
#include "modules/SceVideodec.h"
#include "modules/SceMp4.h"
#include "modules/SceSysmodule.h"
#include "modules/SceDisplay.h"
#include "modules/SceGxm.h"
#include "modules/SceKernelThreadMgr.h"
#include "modules/SceKernelTime.h"
#include "modules/SceLibKernel.h"
#include "modules/SceModulemgr.h"
#include "modules/SceProcessmgr.h"
#include "modules/SceSysmem.h"
#include "modules/SceTouch.h"

static void dk_debug_callback(void *userData, const char *context, DkResult result,
                              const char *message)
{
    char description[256];

    if (result == DkResult_Success) {
        LOG("deko3d debug callback: context: %s, message: %s, result %d", context, message, result);
    } else {
        snprintf(description, sizeof(description), "context: %s, message: %s, result %d", context,
                 message, result);
        fatal_error("deko3d fatal error.", description);
    }
}

static int guest_process_entry(SceSize args, void *argp)
{
    LoadProcess *process = NULL;
    if (args == sizeof(process) && argp) memcpy(&process, argp, sizeof(process));
    int result = load_process_run(process, 0, NULL);
    if(process && process->dependencies_only) {
        /* Resident libraries may create workers. Retain all mappings/native
         * objects until Horizon closes this diagnostic title; do not pretend
         * that joining module_start also joins every thread it created. */
        LOG("LIBRARY_STARTUP_ONLY_RESULT status=0x%x main_skipped=1 close_title=1",result);
        for(;;)svcSleepThread(1000000000);
    }
    /* A returning main or startup failure must also wake the process waiter.
     * A guest calling sceKernelExitProcess itself never returns here. */
    sceKernelExitProcess(result);
    return result;
}

/* Stop the native title without guest callbacks or partial module teardown.
 * libnx appletExit first installs its process-exit continuation; invoke that
 * continuation directly, without running libc destructors or returning to an
 * NRO loader while guest/native workers and mappings are still retained. A raw
 * ExitProcess SVC skips AM's self-exit handshake and causes an error dialog. */
static void NORETURN exit_native_process(bool report)
{
    static atomic_flag exiting=ATOMIC_FLAG_INIT;
    if(atomic_flag_test_and_set_explicit(&exiting,memory_order_acq_rel))
        for(;;)svcSleepThread(1000000000);
    extern u32 __nx_applet_exit_mode;
    AppletType type = appletGetAppletType();
    if (type == AppletType_Application || type == AppletType_SystemApplication ||
        type == AppletType_LibraryApplet) {
        LoaderReturnFn previous = envGetExitFuncPtr();
        __nx_applet_exit_mode = 1;
        if(report)LOG("RETAINED_PROCESS_APPLET_EXIT type=%u guest_teardown_skipped=1", (unsigned)type);
        appletExit();
        LoaderReturnFn continuation = envGetExitFuncPtr();
        if (continuation && continuation != previous) continuation(0);
    }
    /* Unsupported applet context or failed setup: retain the fail-closed SVC.
     * Never return to launch(), its cleanup, or the homebrew loader. */
    svcExitProcess();
    __builtin_unreachable();
}
static void NORETURN exit_retained_process(void) {exit_native_process(true);}
static void NORETURN remote_stop_process(void) {exit_native_process(false);}
static void focus_probe_current(void)
{
    VitaThreadInfo *thread=SceKernelThreadMgr_get_thread_info();
    if(thread)thread_probe_focus((uint32_t)thread->uid);
}
static void stop_thread_probe(void)
{
    media_probe_set_focus_callback(NULL);
    if(thread_probe_finish()!=0)remote_stop_process();
}

static int launch(LoadProcess *process)
{
    DkDeviceMaker device_maker;
    DkDevice dk_device;
    int ret;
    bool modulemgr_initialized=false;
    bool processmgr_initialized=false;
    bool codec_engine_initialized=false;

    /* Initialize deko3d device */
    dkDeviceMakerDefaults(&device_maker);
    device_maker.userData = NULL;
    device_maker.cbDebug = dk_debug_callback;
    device_maker.flags = DkDeviceFlags_YAxisPointsDown;
    dk_device = dkDeviceCreate(&device_maker);

    /* Init modules */
    SceKernelTime_start_process();
    ret = SceSysmem_init(dk_device);
    if (ret != 0)
        goto done;
    ret = SceCodecEngine_init();
    if (ret != 0)
        goto done;
    codec_engine_initialized=true;
    ret = SceLibKernel_init();
    if (ret != 0)
        goto done;
    ret = SceModulemgr_init(process);
    if (ret != 0)
        goto done;
    modulemgr_initialized=true;
    ret = SceProcessmgr_init(process);
    if (ret != 0)
        goto done;
    processmgr_initialized=true;
    ret = SceKernelThreadMgr_init(&process->images[0].tls, process->guest_tp_retargeted);
    if (ret != 0)
        goto done;
    int probe_status=thread_probe_start(SceKernelThreadMgr_probe_context,remote_stop_process);
    if(probe_status==1)media_probe_set_focus_callback(focus_probe_current);
    if(probe_status)LOG("THREAD_CONTEXT_PROBE start=%d",probe_status);
    ret = SceDisplay_init(dk_device);
    if (ret != 0)
        goto done;
    ret = SceGxm_init(dk_device);
    if (ret != 0)
        goto done;
    ret = SceCtrl_init();
    if (ret != 0)
        goto done;
    ret = SceTouch_init();
    if (ret != 0)
        goto done;

    LOG("Entering SceKernelThreadMgr...");

    ret = SceKernelThreadMgr_main_entry_configured(guest_process_entry, sizeof(process), &process,
                                                   &process->images[0].parameters);

    stop_thread_probe();
    LOG("SceKernelThreadMgr returned...");

    if(SceKernelThreadMgr_quiesce()!=0) {
        LOG("PROCESS_EXIT_WITH_LIVE_GUEST_THREADS status=0x%x native_process_exit=1 teardown_skipped=1",ret);
        /* Horizon reclaims the complete address space and all threads together.
         * Do not tear down GPU/TLS/images while guest workers can still use them. */
        exit_retained_process();
    }

    if(SceMp4_finish()!=0) {
        LOG("PROCESS_EXIT_WITH_LIVE_MP4_HANDLES native_process_exit=1 guest_callbacks_skipped=1");
        exit_retained_process();
    }
    if(SceCtrl_finish()!=0) {
        LOG("PROCESS_EXIT_WITH_CTRL_SAMPLER status=0x%x native_process_exit=1 teardown_skipped=1",ret);
        exit_retained_process();
    }
    int gxm_cleanup_result = SceGxm_finish();
    if (gxm_cleanup_result != 0) {
        LOG("GXM shutdown failed: 0x%x", gxm_cleanup_result);
        return gxm_cleanup_result;
    }
    SceDisplay_finish();
    SceKernelThreadMgr_finish();

    SceVideodec_finish();
    SceAudiodec_finish();
    if(SceCodecEngine_finish()!=0) {
        LOG("PROCESS_EXIT_WITH_CODEC_LEASES native_process_exit=1 device_retained=1");
        exit_retained_process();
    }
    if(SceSysmem_finish()!=0) {
        LOG("PROCESS_EXIT_WITH_PINNED_MEMORY native_process_exit=1 device_retained=1");
        exit_retained_process();
    }

    dkDeviceDestroy(dk_device);

    LOG("Process finished! Returned: %d", ret);

done:
    stop_thread_probe();
    if(SceCtrl_finish()!=0) {
        LOG("PROCESS_EXIT_WITH_CTRL_SAMPLER status=0x%x launch_rollback=1 native_process_exit=1 teardown_skipped=1",ret);
        exit_retained_process();
    }
    SceNgs_finish();
    SceVideodec_finish();
    SceAudiodec_finish();
    if(codec_engine_initialized && SceCodecEngine_finish()!=0) {
        LOG("PROCESS_EXIT_WITH_CODEC_LEASES launch_rollback=1 native_process_exit=1");
        exit_retained_process();
    }
    SceAudioInOut_finish();
    SceAppUtil_finish();
    SceNet_finish();
    v2h_netcheck_finish();
    SceNpTrophy_finish();
    SceSysmodule_finish();
    if (processmgr_initialized) SceProcessmgr_finish();
    if (modulemgr_initialized) SceModulemgr_finish();
    return ret;
}

static void create_vita2hos_paths()
{
    mkdir(VITA2HOS_ROOT_PATH, 0755);
    mkdir(VITA2HOS_DUMP_PATH, 0755);
    mkdir(VITA2HOS_DUMP_SHADER_PATH, 0755);
}

static LoadRetryPacket read_layout_retry(void)
{
    LoadRetryPacket packet = {0};
    AppletStorage storage;
    if (R_SUCCEEDED(appletPopLaunchParameter(&storage, AppletLaunchParameterKind_UserChannel))) {
        s64 size;
        if (R_FAILED(appletStorageGetSize(&storage, &size)) || size != sizeof(packet) ||
            R_FAILED(appletStorageRead(&storage, 0, &packet, sizeof(packet))))
            memset(&packet, 0, sizeof(packet));
        appletStorageClose(&storage);
    }
    return packet;
}

typedef struct {FILE *file;size_t bytes;} PreflightFile;
static bool preflight_read(void *user,uint64_t offset,void *data,size_t size)
{
    PreflightFile *input=user;
    if(offset>LONG_MAX || fseek(input->file,(long)offset,SEEK_SET))return false;
    size_t got=fread(data,1,size,input->file);input->bytes+=got;return got==size;
}
static bool preflight_guest(uint64_t *tag)
{
    *tag=0;
    uint64_t start=armGetSystemTick();
    const u32 ids[]={InfoType_AliasRegionAddress,InfoType_AliasRegionSize,
                     InfoType_HeapRegionAddress,InfoType_HeapRegionSize};
    u64 values[4];
    for(unsigned i=0;i<4;++i)if(R_FAILED(svcGetInfo(&values[i],ids[i],CUR_PROCESS_HANDLE,0)))return false;
    LoadPreflightRegion regions[]={{values[0],values[1]},{values[2],values[3]}};
    FILE *file=fopen(VITA2HOS_EXE_FILE,"rb");if(!file)return false;
    bool conflict=false;long size;size_t metadata_bytes=0;
    LoadPreflightConflict detail={0};
    if(!fseek(file,0,SEEK_END) && (size=ftell(file))>=0) {
        PreflightFile input={file,0};
        conflict=load_preflight_conflict_detail(preflight_read,&input,(uint64_t)size,regions,2,tag,&detail);
        metadata_bytes=input.bytes;
        if(*tag) {
            uint64_t now=armGetSystemTick();
            uint64_t preflight_us=armTicksToNs(now-start)/1000;
            uint64_t time_us=armTicksToNs(now)/1000;
            LOG("LOAD_LAYOUT_PREFLIGHT conflict=%u metadata_bytes=%zu file_bytes=%ld",
                (unsigned)conflict,metadata_bytes,size);
            LOG("LOAD_LAYOUT_REGIONS alias_begin=0x%016" PRIx64 " alias_end=0x%016" PRIx64
                " heap_begin=0x%016" PRIx64 " heap_end=0x%016" PRIx64
                " preflight_us=%" PRIu64 " time_us=%" PRIu64,
                regions[0].start,regions[0].start+regions[0].size,
                regions[1].start,regions[1].start+regions[1].size,preflight_us,time_us);
            if(conflict)
                LOG("LOAD_LAYOUT_CONFLICT segment=%u guest_begin=0x%08" PRIx64
                    " guest_end=0x%08" PRIx64 " region=%s region_begin=0x%016" PRIx64
                    " region_end=0x%016" PRIx64 " time_us=%" PRIu64,
                    detail.segment_index,detail.guest_start,detail.guest_end,
                    detail.region_index==0?"alias":"heap",detail.region_start,detail.region_end,time_us);
        }
    }
    fclose(file);return conflict;
}

int main(int argc, char *argv[])
{
    time_t now;
    char timestr[32];
    LoadProcess process = {0};
    int ret;
    LoadRetryPacket previous_retry = read_layout_retry();

    /* Initialize the socket library */
    Result sockets_result=socketInitializeDefault();
    SceNet_set_host_ready(R_SUCCEEDED(sockets_result));

    /* Initialize netlog */
    netlog_init();

    create_vita2hos_paths();
#ifndef NDEBUG
    log_init(LOG_DEVICE_SVC | LOG_DEVICE_NETLOG | LOG_DEVICE_FILE);
#else
    log_init(LOG_DEVICE_SVC | LOG_DEVICE_NETLOG);
#endif

    LOG("vita2hos " VITA2HOS_MAJOR "." VITA2HOS_MINOR "." VITA2HOS_PATCH "-" VITA2HOS_HASH
        " (" __DATE__ " " __TIME__ ")");

    now = time(NULL);
    strftime(timestr, sizeof(timestr), "%c", localtime(&now));
    LOG("Starting at %s", timestr);
    LOG("HOST_NETWORK sockets_result=0x%x",sockets_result);
    errno=0;
    int control=SceNet_host_ready()?host_control_start(remote_stop_process):
        (host_control_enabled()?-1:0);
    int control_errno=errno;
    LOG("HOST_CONTROL status=%d errno=%d",control,control<0?control_errno:0);
    if(control<0) {
        LOG("Requested native stop control unavailable; ending title before guest launch");
        remote_stop_process();
    }

    int math_probe=gxm_shader_math_probe();
    if(math_probe) {
        if(math_probe==-2)remote_stop_process();
        LOG("SHADER_MATH_PROBE result=%d",math_probe);
        if(host_control_finish()<0)remote_stop_process();
        return math_probe<0?1:0;
    }
    int output_probe=uam_output_probe();
    if(output_probe) {
        LOG("UAM_OUTPUT_PROBE result=%d",output_probe);
        if(host_control_finish()<0)remote_stop_process();
        return output_probe<0?1:0;
    }
    int async_probe=uam_cache_async_probe();
    if(async_probe) {
        LOG("UAM_ASYNC_PROBE result=%d",async_probe);
        if(async_probe==-2 || host_control_finish()<0)remote_stop_process();
        return async_probe<0?1:0;
    }
    async_probe=gxp_cache_async_probe();
    if(async_probe) {
        LOG("GXP_ASYNC_PROBE result=%d",async_probe);
        if(async_probe==-2 || host_control_finish()<0)remote_stop_process();
        return async_probe<0?1:0;
    }
    int cache_probe=cache_stream_probe();
    if(cache_probe) {
        LOG("CACHE_STREAM_PROBE result=%d",cache_probe);
        if(host_control_finish()<0)remote_stop_process();
        return cache_probe<0?1:0;
    }

    bool dependencies_only=false;
    if(launch_mode_file(VITA2HOS_LAUNCH_MODE_FILE,&dependencies_only)<0)
        fatal_error("Invalid launch mode.","Use normal or dependencies-only in /vita2hos/launch-mode.txt.");
    LoadModulePaths modules;
    if (load_module_paths_file(&modules, VITA2HOS_MODULES_FILE, VITA2HOS_APP0_PATH) < 0)
        fatal_error("Error reading guest module list.",
                    "Check /vita2hos/modules.txt and /vita2hos/log.txt.");
    uint64_t layout_tag=0;
    if(preflight_guest(&layout_tag))ret=LOAD_LAYOUT_CONFLICT;
    else ret = load_process_load_app(&process, VITA2HOS_EXE_FILE, VITA2HOS_APP0_PATH, &modules);
    if (ret == LOAD_LAYOUT_CONFLICT) {
        /* A metadata tag is only a retry identity. Full content hashing,
         * validation and mapping still run on every feasible layout. */
        uint64_t retry_tag=layout_tag?layout_tag:process.source_tag;
        u64 program_id = 0;
        LoadRetryPacket next;
        Result result = svcGetInfo(&program_id, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
        LOG("Layout retry host program ID: 0x%016" PRIx64 ", query result 0x%x", program_id, result);
        if (R_SUCCEEDED(result) && appletGetAppletType() == AppletType_Application &&
            load_retry_next(&previous_retry, retry_tag, program_id, &next)) {
            LOG("Restarting vita2hos for a compatible address layout: attempt %u/%u",
                next.attempts, LOAD_LAYOUT_RETRY_LIMIT);
            /* Successful appletRestartProgram need not return. Release the
             * outgoing endpoint and status before its successor can start. */
            if(host_control_finish()<0)remote_stop_process();
            result = appletRestartProgram(&next, sizeof(next));
            LOG("Address-layout restart request returned: 0x%x", result);
            if (R_SUCCEEDED(result)) return 0;
            /* The outgoing control service is already retired. Do not leave
             * an unattended error dialog with no remaining stop endpoint. */
            remote_stop_process();
        }
        LOG("Fixed-address layout unavailable; restart count %u, request result 0x%x",
            load_retry_count(&previous_retry, retry_tag), result);
        fatal_error("Could not reserve memory for the Vita program.",
                    "Relaunch vita2hos to try another layout. Details: /vita2hos/log.txt");
    }
    if (ret == 0) {
        LOG("Compatible layout after %u restarts", load_retry_count(&previous_retry, layout_tag?layout_tag:process.source_tag));
        LOG("Launching PlayStation Vita executable!");

        process.dependencies_only=dependencies_only;
        if(dependencies_only)LOG("Launch mode: dependencies-only; game main will be skipped");
        /* Start guest dependencies, then enter main unless diagnostics disable it. */
        LOG("GXP_CACHE_ASYNC start=%d",v2h_gxp_cache_start());
        ret = launch(&process);
        if(v2h_gxp_cache_finish()<0) {
            LOG("GXP_CACHE_ASYNC active writer retained; native process exit required");
            remote_stop_process();
        }

        LOG("Returned from launch with result: %d", ret);

        /* Release guest code and data mappings after execution has stopped. */
        int launch_result=ret;
        Result close_result=load_process_close(&process);
        LOG("load_process_close() returned: 0x%x", close_result);
        ret=R_FAILED(close_result) ? (int)close_result : launch_result;
    } else {
        fatal_error("Error loading PlayStation Vita executable.",
                    "Make sure to place it to '" VITA2HOS_EXE_FILE "'");
    }

    if(host_control_finish()<0)remote_stop_process();
    return 0;
}

void NORETURN fatal_error(const char *dialog_message, const char *fullscreen_message)
{
    extern u32 __nx_applet_exit_mode;
    ErrorApplicationConfig c;

    LOG("%s %s", dialog_message, fullscreen_message);

    errorApplicationCreate(&c, dialog_message, fullscreen_message);
    errorApplicationShow(&c);

    __nx_applet_exit_mode = 1;
    exit(1);
}

void NORETURN __assert_func(const char *file, int line, const char *func, const char *failedexpr)
{
    char message[256];

    snprintf(message, sizeof(message), "assertion \"%s\" failed: file \"%s\", line %d%s%s\n",
             failedexpr, file, line, func ? ", function: " : "", func ? func : "");

    fatal_error("Assertion failed.", message);
}
