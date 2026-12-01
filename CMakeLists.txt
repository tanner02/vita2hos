cmake_minimum_required(VERSION 3.13)

set(VITA2HOS_MAJOR 0)
set(VITA2HOS_MINOR 4)
set(VITA2HOS_PATCH 0)
execute_process(COMMAND
    git describe --dirty --always --exclude '*'
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE VITA2HOS_HASH
    OUTPUT_STRIP_TRAILING_WHITESPACE
)

project(
    vita2hos
    VERSION ${VITA2HOS_MAJOR}.${VITA2HOS_MINOR}.${VITA2HOS_PATCH}
    LANGUAGES C CXX ASM
)

# Overwrite libnx location
set(NX_ROOT ${DEVKITPRO}/libnx32)

include(Platform/NintendoSwitch)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Horizon relocates the executable at load time. This also covers static
# dependencies such as the shader recompiler, whose code is linked into it.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(VITA_HEADERS ${CMAKE_SOURCE_DIR}/external/vita-headers)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ${NX_ARCH_SETTINGS} ${NX_COMMON_FLAGS} -idirafter ${VITA_HEADERS}/include")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${NX_ARCH_SETTINGS} ${NX_COMMON_FLAGS} -idirafter ${VITA_HEADERS}/include")

add_compile_options(
    -Wall
    -Wimplicit-fallthrough=3
    -Wdouble-promotion
    -fstack-usage
    -fdata-sections
    -ffunction-sections
)

add_subdirectory(external)

# Caller-owned guest heaps must never grow into the native malloc arena.
add_library(vita_mspace STATIC external/dlmalloc/dlmalloc.cc)
target_compile_definitions(vita_mspace PRIVATE ONLY_MSPACES=1 USE_LOCKS=0
    HAVE_MMAP=0 HAVE_MORECORE=0 NO_MALLOC_STATS=1)

option(VITA2HOS_SHADER_REPLAY_PROBE "Replace optional math probe with fixed-layout private shader replay" OFF)
option(VITA2HOS_CACHE_STORE_TIMING "Emit bounded per-store phase timing records to netlog" OFF)
add_executable(vita2hos
    source/savedata_identity.c
    source/savedata_mount.c
    source/savedata_slots.c
    source/vita_sha1.c
    source/uam_shader_cache.c
    source/cache_stream.c
    source/cache_stream_probe.c
    source/trophy_archive.c
    source/guest_tls.c
    source/guest_cleanup.c
    source/netcheck_dialog.c
    source/net_errno.c
    source/net_datagram.c
    source/net_message.c
    source/net_horizon_message.c
    source/net_p2p.c
    source/net_socket.c
    source/modules/SceNetSocket.c
    source/thread_events.c
    source/display_state.c
    source/power_tick.c
    source/guest_tp.c
    source/guest_tp_plan.c
    source/guest_tp_arm.c
    source/gxm_uniform.c
    source/gxm_uniform_layout.c
    source/gxm_uniform_staging.c
    source/gxm_draw.c
    source/gxm_ordered_draw.c
    source/gxm_driver_memory.c
    source/gxm_render_surface.c
    source/gxm_viewport.c
    source/gxm_vfp.c
    source/gxm_region_clip.c
    source/gxm_blend.c
    source/gxm_surface.c
    source/gxm_diagnostics.c
    source/gxm_depth_transfer.c
    source/gxm_depth_staging.c
    source/gxm_notification.c
    source/gxm_fragment_control.c
    source/gxm_shader_code.c
    source/gxm_program_registry.c
    source/gxm_program.c
    source/gxm_program_ref.c
    source/gxm_texture.c
    source/gxm_texture_layout.c
    source/gxm_texture_usage.c
    source/gxm_texture_staging.c
    source/gxm_texture_cache.c
    source/codec_pool.c
    source/gxm_shader_identity.c
    source/gxm_shader_input_capture.c
    source/gxm_draw_capture.c
    source/gxm_compiled_cache.c
    source/gxm_cache_async.c
    source/gxm_cache_async_probe.c
    source/deko_utils.c
    source/load.c
    source/load_bind.c
    source/load_process.c
    source/load_process_run.c
    source/launch_mode.c
    source/missing_imports.c
    source/media_probe.c
    source/mp4_box.c
    source/mp4_input.c
    source/guest_memory.c
    source/mp4_session.c
    source/mp4_movie.c
    source/mp4_samples.c
    source/mp4_avc.c
    source/mp4_audio.c
    source/mp4_time.c
    source/video_frame.c
    source/modules/SceMp4.c
    source/missing_import_stubs.cpp
    source/load_module_info.c
    source/modules/SceNpTrophy.c
    source/modules/SceSysmodule.c
    source/modules/SceAppUtil.c
    source/modules/SceNpManager.c
    source/modules/SceNgs.c
    source/modules/SceCodecEngine.c
    source/modules/SceVideodec.c
    source/modules/SceAudiodec.c
    source/modules/SceNpUtility.c
    source/modules/SceNpBasic.c
    source/modules/SceNpMessage.c
    source/modules/SceCamera.c
    source/modules/SceIme.c
    source/modules/SceAudioInOut.c
    source/modules/SceFiber.c
    source/modules/SceSystemMisc.c
    source/modules/SceCommonDialog.c
    source/modules/SceLibHttp.c
    source/modules/SceLibSsl.c
    source/modules/SceNpActivity.c
    source/modules/SceNpCommon.c
    source/modules/SceNpCommerce2.c
    source/modules/SceNpSignaling.c
    source/modules/SceNearUtil.c
    source/modules/SceNet.c
    source/modules/SceModulemgr.c
    source/modules/SceRtc.c
    source/modules/SceFios2Kernel.c
    source/modules/SceProcessmgr.c
    source/load_module_paths.c
    source/load_exports.c
    source/load_fixed.c
    source/load_fixed_layout.c
    source/load_image.c
    source/load_retry.c
    source/load_preflight.c
    source/host_control.c
    source/native_thread_context.c
    source/native_context_svc.s
    source/native_fpscr.S
    source/thread_probe.c
    source/thread_probe_request.c
    source/load_layout.c
    source/load_format.c
    source/load_relocate.c
    source/load_var_relocate.c
    source/log.c
    source/log_file.c
    source/main.c
    source/module.c
    source/netlog.c
    source/uam_compiler_iface_c.cpp
    source/uam_output_probe.cpp
    $<IF:$<BOOL:${VITA2HOS_SHADER_REPLAY_PROBE}>,tests/native/shader_replay.cpp,source/gxm_shader_math_probe.cpp>
    source/util.c
    source/vita3k_shader_recompiler_iface_c.cpp
    source/modules/SceCtrl.c
    source/modules/ScePerf.c
    source/modules/SceDisplay.c
    source/modules/SceGxm.c
    source/modules/SceKernelThreadMgr.c
    source/modules/SceEventFlag.c
    source/modules/SceSemaphore.c
    source/modules/SceLwMutex.c
    source/modules/SceRWLock.c
    source/modules/SceKernelTime.c
    source/modules/SceLibKernel.c
    source/modules/SceClib.c
    source/modules/SceMspace.c
    source/modules/SceLibc.c
    source/modules/SceLibm.c
    source/modules/SceSysmem.c
    source/modules/SceTouch.c
)

target_include_directories(vita2hos PRIVATE
    include
    ${NX_ROOT}/include/uam/mesa-imported
)

if(NOT VITA2HOS_SHADER_REPLAY_PROBE)
    target_sources(vita2hos PRIVATE source/gxm_bc3_probe.cpp)
endif()

# Only the GXM import adapters use the VFP variant PCS. Internal calls and
# libnx/deko3d keep the existing base PCS; softfp allows the adapter instructions.
set_source_files_properties(source/gxm_vfp.c PROPERTIES
    COMPILE_OPTIONS "-mfpu=neon;-mfloat-abi=softfp")

# Integer NEON color conversion keeps the base PCS: no VFP arguments cross
# this file's boundary. Other translation units retain their existing options.
set_source_files_properties(source/video_frame.c PROPERTIES
    COMPILE_OPTIONS "-mfpu=neon;-mfloat-abi=softfp")
set_source_files_properties(source/gxm_texture_layout.c PROPERTIES
    COMPILE_OPTIONS "-mfpu=neon;-mfloat-abi=softfp")

# Exact texture snapshots are often compared against uncached guest memory.
# Keep the existing soft-float argument ABI while enabling bounded NEON loads
# in this object, as for the conversion helpers above.
set_source_files_properties(source/gxm_texture_cache.c PROPERTIES
    COMPILE_OPTIONS "-mfpu=neon;-mfloat-abi=softfp")
# The optional native fixture saves/restores FPSCR; retain the core-register
# argument ABI while enabling its explicit VFP register instructions.
set_source_files_properties(source/gxm_shader_math_probe.cpp source/gxm_bc3_probe.cpp tests/native/shader_replay.cpp PROPERTIES
    COMPILE_OPTIONS "-mfpu=neon;-mfloat-abi=softfp")

# Specialize only the two owned cache writers' stream creation. The adapter
# changes stdio buffering, not serialization, validation or shader generation.
# Keep those implementation inputs and both binary compatibility keys intact.
set_property(SOURCE source/uam_shader_cache.c source/gxm_compiled_cache.c APPEND
    PROPERTY COMPILE_DEFINITIONS fdopen=v2h_cache_fdopen)
if(VITA2HOS_CACHE_STORE_TIMING)
    set_property(SOURCE source/uam_shader_cache.c source/gxm_compiled_cache.c APPEND
        PROPERTY COMPILE_DEFINITIONS VITA2HOS_CACHE_STORE_TIMING=1)
endif()
# Storage scheduling only: keep compiler output and the validated atomic disk
# format unchanged, using the existing bounded background cache worker.
set_property(SOURCE source/uam_compiler_iface_c.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    uam_cache_load=v2h_uam_cache_load uam_cache_store=v2h_uam_cache_store)
set_property(SOURCE source/modules/SceGxm.c APPEND PROPERTY COMPILE_DEFINITIONS
    gxm_compiled_cache_load=v2h_gxp_cache_load
    gxm_compiled_cache_store=v2h_gxp_cache_store
    gxm_shader_identity=v2h_shader_input_identity)

target_compile_options(vita2hos PRIVATE
    -Wextra
    -Wno-unused-parameter
)

target_compile_definitions(vita2hos PRIVATE
    VITA2HOS_MAJOR="${VITA2HOS_MAJOR}"
    VITA2HOS_MINOR="${VITA2HOS_MINOR}"
    VITA2HOS_PATCH="${VITA2HOS_PATCH}"
    VITA2HOS_HASH="${VITA2HOS_HASH}"
)

include("${CMAKE_SOURCE_DIR}/cmake/UamCloneFix.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/UamMemoryWriter.cmake")
vita2hos_uam_memory_writer(vita2hos "${NX_ROOT}")
vita2hos_fix_uam_clone("${NX_ROOT}")
target_compile_definitions(vita2hos PRIVATE UAM_CACHE_REVISION="${VITA2HOS_UAM_CACHE_REVISION}")
include("${CMAKE_SOURCE_DIR}/cmake/GxpTranslationCache.cmake")
vita2hos_gxp_translation_cache(vita2hos "${NX_ROOT}")

target_link_libraries(vita2hos PRIVATE
    vita_mspace
    vita_trophy_xml
    vita_atrac9
    shader
    spirv-cross-core
    fmt
    vita_uam
    miniz
    mlib
    $<$<CONFIG:Debug>:deko3dd>
    $<$<CONFIG:Release>:deko3d>
)
include("${CMAKE_SOURCE_DIR}/cmake/AvcDecoder.cmake")

target_link_directories(vita2hos PRIVATE
    ${NX_ROOT}/lib
)

target_link_options(vita2hos PRIVATE
    # Select the toolchain's PIC multilibs for libc, libm and libstdc++ too.
    -fPIE
    -specs=${NX_ROOT}/switch32.specs
    -Wl,-Map,${CMAKE_PROJECT_NAME}.map
)

find_program(NX_ELF2NSO_EXE NAMES elf2nso HINTS "${DEVKITPRO}/tools/bin")
find_program(NX_NPDMTOOL_EXE NAMES npdmtool HINTS "${DEVKITPRO}/tools/bin")
find_program(NX_BUILD_PFS0_EXE NAMES build_pfs0 HINTS "${DEVKITPRO}/tools/bin")

nx_create_exefs(${CMAKE_PROJECT_NAME}
    CONFIG ${CMAKE_PROJECT_NAME}.json
)

add_custom_target(send
    COMMAND curl -T ${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_PROJECT_NAME}.nsp --user switch:switch ftp://$ENV{SWITCHIP}:5000/vita2hos/vita2hos.nsp
    DEPENDS ${CMAKE_PROJECT_NAME}_nsp
)
