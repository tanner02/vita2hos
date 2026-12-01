#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build_dir=$(mktemp -d)
trap 'rm -rf "$build_dir"' EXIT HUP INT TERM
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DTEST_THREADED_MUTEX -Itests/host/stubs -Iinclude tests/host/netcheck_dialog.c \
    source/netcheck_dialog.c tests/host/guest_memory_host.c -pthread -o "$build_dir/netcheck_dialog"
"$build_dir/netcheck_dialog"
"${CXX:-c++}" -std=c++17 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DONLY_MSPACES=1 -DUSE_LOCKS=0 -DHAVE_MMAP=0 -DHAVE_MORECORE=0 -DNO_MALLOC_STATS=1 \
    -c external/dlmalloc/dlmalloc.cc -o "$build_dir/mspace_backend.o"
"${CC:-cc}" -std=gnu11 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DTEST_THREADED_MUTEX -Itests/host/stubs -Iinclude -Iexternal/vita-headers/include \
    -c source/missing_imports.c -o "$build_dir/missing_imports.o"
"${CC:-cc}" -std=gnu11 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DTEST_THREADED_MUTEX -Itests/host/stubs -Iinclude \
    -c source/media_probe.c -o "$build_dir/media_probe.o"
"${CC:-cc}" -std=gnu11 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude -c source/guest_cleanup.c -o "$build_dir/guest_cleanup.o"
"${CXX:-c++}" -std=c++17 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude -c source/missing_import_stubs.cpp -o "$build_dir/missing_import_stubs.o"
"${CC:-cc}" -std=gnu11 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude -c source/vita_sha1.c -o "$build_dir/vita_sha1.o"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude -c source/uam_shader_cache.c -o "$build_dir/uam_shader_cache.o"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude -c source/cache_stream.c -o "$build_dir/cache_stream.o"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude -Duam_cache_load=baseline_load -Duam_cache_store=baseline_store -Duam_cache_store_progress_get=baseline_progress_get \
    -c source/uam_shader_cache.c -o "$build_dir/cache_baseline.o"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude -Duam_cache_load=buffered_load -Duam_cache_store=buffered_store -Duam_cache_store_progress_get=buffered_progress_get -Dfdopen=v2h_cache_fdopen \
    -c source/uam_shader_cache.c -o "$build_dir/cache_buffered.o"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude tests/host/cache_stream_compat.c "$build_dir/cache_baseline.o" "$build_dir/cache_buffered.o" \
    "$build_dir/cache_stream.o" "$build_dir/vita_sha1.o" -o "$build_dir/cache_stream_compat"
"$build_dir/cache_stream_compat"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude tests/host/cache_stream.c -o "$build_dir/cache_stream"
"$build_dir/cache_stream"
"${CC:-cc}" -std=gnu11 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude -c tests/host/crypto_adapter.c -o "$build_dir/trophy_archive.o"
for source in source/trophy_metadata.cpp external/Vita3K/external/pugixml/src/pugixml.cpp; do
    name=$(basename "$source" .cpp)
    "${CXX:-c++}" -std=c++17 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
        -DPUGIXML_NO_EXCEPTIONS -DPUGIXML_NO_XPATH -Iinclude -Iexternal/Vita3K/external/pugixml/src \
        -c "$source" -o "$build_dir/$name.o"
done
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude -Iexternal/Vita3K/external/pugixml/src tests/host/trophy_metadata.cpp "$build_dir/trophy_metadata.o" "$build_dir/pugixml.o" \
    -o "$build_dir/trophy_metadata"
"$build_dir/trophy_metadata"
"${CC:-cc}" -std=gnu11 -O2 -fsanitize=address,undefined -Iinclude \
    -c source/savedata_mount.c -o "$build_dir/savedata_mount.o"
# Compile the same prepared ATRAC9 sources used by the native target.
atrac9_source=external/Vita3K/external/LibAtrac9/C/src
python3 tools/prepare-atrac9.py --source "$atrac9_source" --output "$build_dir/atrac9"
for source in "$atrac9_source"/*.c; do
    name=$(basename "$source")
    case "$name" in utility.c|bit_reader.c|bit_allocation.c|unpack.c) source="$build_dir/atrac9/$name" ;; esac
    "${CC:-cc}" -std=c99 -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
        -I"$atrac9_source" -c "$source" -o "$build_dir/atrac9-${name%.c}.o"
done
ar rcs "$build_dir/libvita_atrac9.a" "$build_dir"/atrac9-*.o

for test in guest_memory mp4_box mp4_input mp4_input_control mp4_session mp4_exports mp4_movie mp4_samples mp4_avc mp4_sps mp4_audio mp4_time video_frame videodec_disabled apputil_slots savedata_identity savedata_slots gxm_ring display_state vita_sha1 trophy_context trophy_archive trophy_lifecycle trophy_unlock net_errno net_p2p net_horizon_cmsg net_horizon_message net_message_native net_socket net_datagram net_exports net_lifecycle net_control ngs audio_out audio_in audiodec native_pad ctrl fios_overlay file_paths file_metadata standard_io file_io file_io_threads file_io_positioned util_io log_file module_exports missing_imports media_probe media_perf module_info process_params power_tick gxm_uniform gxm_uniform_layout gxm_uniform_staging gxm_staging_pool uam_output_layout uam_shader_cache cache_store_timing cache_shards cache_shards_native cache_file_rename_native gxm_draw gxm_ordered_draw gxm_packed_input gxm_driver_memory gxm_render_surface gxm_viewport gxm_region_clip gxm_blend gxm_surface gxm_diagnostics gxm_depth_transfer gxm_depth_staging gxm_notification gxm_fragment_control gxm_shader_code gxm_program_registry gxm_program_ref gxm_program gxm_texture gxm_texture_layout gxm_texture_gamma gxm_texture_yuv gxm_texture_packing gxm_texture_usage gxm_texture_mips gxm_texture_bc gxm_texture_staging gxm_texture_cache gxm_shader_identity gxm_shader_input_capture gxm_draw_capture gxm_compiled_cache cache_store_progress cache_directory_native gxm_cache_async libc_exports clib_exports libm_exports sysmem sysmem_threads event_flags semaphores lwmutex mutex lwcond cond rwlock mspace kernel_time rtc load_exports load_module_info load_bind load_process load_process_run launch_mode load_module_paths load_layout load_fixed load_retry load_format load_relocate guest_tls guest_tp guest_tp_plan thread_events thread_runtime module_start_threads tls_probe; do
extra_objects=
test_cflags=
if [ "$test" = mp4_session ] || [ "$test" = mp4_exports ]; then
    python3 tests/host/mp4_session_fixture.py "$build_dir/mp4_session_fixture.h"
    test_cflags="-I$build_dir"
    if [ "$test" = mp4_session ]; then python3 tests/host/mp4_codec_fixture.py "$build_dir/mp4_codec_fixture.h"; fi
fi
if [ "$test" = mp4_time ]; then
    python3 tests/host/mp4_time_vectors.py "$build_dir/mp4_time_vectors.h"
    test_cflags="-I$build_dir"
fi
if [ "$test" = trophy_unlock ]; then test_cflags="-ftrivial-auto-var-init=pattern"; fi
if [ "$test" = mspace ]; then extra_objects="$build_dir/mspace_backend.o -lstdc++"; fi
case "$test" in
net_errno) extra_objects="source/net_errno.c" ;;
net_socket) extra_objects="source/net_errno.c source/net_datagram.c source/net_p2p.c source/net_message.c source/net_horizon_message.c"; test_cflags="-DTEST_THREADED_MUTEX" ;;
net_p2p) extra_objects="source/net_p2p.c" ;;
net_horizon_message) extra_objects="source/net_horizon_message.c" ;;
net_message_native) extra_objects="source/net_horizon_message.c source/net_errno.c" ;;
net_datagram|net_exports|net_lifecycle) extra_objects="source/net_socket.c source/net_errno.c source/net_datagram.c source/net_p2p.c source/net_message.c source/net_horizon_message.c tests/host/guest_memory_host.c"; test_cflags="-DTEST_THREADED_MUTEX" ;;
net_control) extra_objects="tests/host/guest_memory_host.c"; test_cflags="-DTEST_THREADED_MUTEX" ;;
media_probe) extra_objects="source/mp4_box.c source/mp4_movie.c source/mp4_samples.c source/mp4_input.c source/mp4_session.c source/mp4_avc.c source/mp4_audio.c source/mp4_time.c tests/host/guest_memory_host.c" ;;
audiodec) extra_objects="$build_dir/libvita_atrac9.a"; test_cflags="-no-pie -I$atrac9_source" ;;
uam_shader_cache) extra_objects="$build_dir/vita_sha1.o" ;;
cache_shards) extra_objects="$build_dir/vita_sha1.o" ;;
cache_shards_native) extra_objects="$build_dir/vita_sha1.o source/uam_shader_cache.c -pthread" ;;
cache_store_timing) extra_objects="$build_dir/vita_sha1.o" ;;
cache_file_rename_native) extra_objects="$build_dir/vita_sha1.o" ;;
gxm_compiled_cache) extra_objects="$build_dir/vita_sha1.o source/uam_shader_cache.c" ;;
cache_store_progress) extra_objects="$build_dir/vita_sha1.o $build_dir/uam_shader_cache.o -pthread" ;;
cache_directory_native) extra_objects="$build_dir/vita_sha1.o source/uam_shader_cache.c -pthread" ;;
gxm_cache_async) extra_objects="$build_dir/vita_sha1.o source/uam_shader_cache.c -pthread" ;;
gxm_draw_capture) extra_objects="$build_dir/vita_sha1.o -pthread" ;;
gxm_shader_input_capture) extra_objects="$build_dir/vita_sha1.o" ;;
apputil_slots|savedata_slots) extra_objects="$build_dir/vita_sha1.o" ;;
trophy_archive|vita_sha1) extra_objects="$build_dir/vita_sha1.o -lcrypto" ;;
trophy_lifecycle|trophy_context|trophy_unlock)
    extra_objects="$build_dir/vita_sha1.o $build_dir/trophy_archive.o $build_dir/trophy_metadata.o $build_dir/pugixml.o -lstdc++ -lcrypto" ;;
missing_imports|load_bind|load_fixed|load_process)
    extra_objects="$build_dir/missing_imports.o $build_dir/missing_import_stubs.o -lstdc++" ;;
esac
  case "$test" in
  apputil_slots|net_lifecycle|trophy_lifecycle|trophy_unlock|missing_imports|load_bind|load_fixed|load_process|lwmutex|mutex|lwcond|cond)
      extra_objects="$extra_objects $build_dir/media_probe.o" ;;
  esac
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g \
    -Itests/host/stubs -Iinclude -Iexternal/mlib -Iexternal/vita-headers/include \
    $test_cflags "tests/host/$test.c" $extra_objects "$build_dir/guest_cleanup.o" "$build_dir/savedata_mount.o" -o "$build_dir/$test" -lm -pthread
"$build_dir/$test"
if [ "$test" = gxm_draw_capture ]; then
    for mode in disabled bytes collision input-collision stream-fail write-fail concurrent inputs texture-cap color-match color-nonmatch color-quota color-bad-width color-bad-pitch color-bad-format color-bad-gamma color-bad-overflow color-bad-scratch pair-success pair-collision pair-post-fail pair-quota pair-skip pair-invalid; do
        "$build_dir/$test" "$mode"
    done
fi
if [ "$test" = gxm_shader_input_capture ]; then
    for mode in disabled bytes collision stream-fail write-fail concurrent text; do
        "$build_dir/$test" "$mode"
    done
fi
if [ "$test" = gxm_cache_async ]; then
      for mode in create-fail start-fail close-fail wait-fail cold-finish quiet forced forced-stop uam affinity-7 affinity-15 affinity-5 affinity-2 affinity-1 affinity-empty affinity-query-fail affinity-set-fail; do
        "$build_dir/$test" "$mode"
    done
fi
done

# Synthetic guest slots require low 32-bit addresses on the host.
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -no-pie \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs tests/host/startup_observer.c -o "$build_dir/startup_observer"
"$build_dir/startup_observer"

"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude tests/host/uam_compile.cpp -o "$build_dir/uam_compile" -pthread
"$build_dir/uam_compile"

"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DUAM_CAPTURE_PREFIX="\"$build_dir/uam-cache-pending\"" \
    -Itests/host/stubs -Iinclude tests/host/uam_cache_compile.cpp \
    "$build_dir/uam_shader_cache.o" "$build_dir/vita_sha1.o" -o "$build_dir/uam_cache_compile" -pthread
"$build_dir/uam_cache_compile"

"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude tests/host/shader_translation.cpp source/gxm_uniform_layout.c -o "$build_dir/shader_translation"
"$build_dir/shader_translation"

# Switch builds use non-PIC objects; pointer tables must still permit relocation.
"${CC:-cc}" -std=gnu11 -fno-pic -fno-pie -Iinclude \
    -c tests/host/module_exports.c -o "$build_dir/module_exports.o"
for section in TestLibrary_func_table exported_libraries exported_variables; do
    readelf -SW "$build_dir/module_exports.o" | \
        awk -v name="$section" '{ for (i=1; i+6<=NF; ++i) if ($i == name && $(i+6) ~ /W/) found=1 } END { exit !found }'
done

"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude tests/host/host_control.c -pthread -o "$build_dir/host_control"
"$build_dir/host_control"
python3 tests/host/test_remote_stop.py
python3 tests/host/test_remote_cache_status.py
python3 tests/host/test_draw_inputs.py
python3 tests/host/test_shader_text.py
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude tests/host/guest_stack_candidates.c -o "$build_dir/guest_stack_candidates"
"$build_dir/guest_stack_candidates"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude -Iexternal/vita-headers/include tests/host/lwmutex_trace.c -pthread -o "$build_dir/lwmutex_trace"
"$build_dir/lwmutex_trace"

python3 tests/host/test_gxp_cache_revision.py

"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude -Iexternal/vita-headers/include tests/host/load_preflight.c -o "$build_dir/load_preflight"
"$build_dir/load_preflight"

"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude tests/host/byte_equal.c -o "$build_dir/byte_equal"
"$build_dir/byte_equal"

"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude tests/host/native_thread_context.c -o "$build_dir/native_thread_context"
"$build_dir/native_thread_context"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude tests/host/thread_probe.c source/thread_probe_request.c -pthread -o "$build_dir/thread_probe"
"$build_dir/thread_probe"
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude tests/host/thread_probe_requests.c source/thread_probe_request.c -pthread -o "$build_dir/thread_probe_requests"
"$build_dir/thread_probe_requests"
python3 tests/host/test_thread_probe_request.py
python3 tests/host/test_shader_input_decode.py
python3 tests/host/test_draw_state_decode.py
python3 tests/host/test_draw_color.py
python3 tests/host/test_color_capture_lifecycle.py
python3 tests/host/test_native_replay_config.py
python3 tests/host/test_framebuffer_gamma_report.py

"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Iinclude tests/host/codec_pool.c -o "$build_dir/codec_pool"
"$build_dir/codec_pool"

"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all \
    -Itests/host/stubs -Iinclude -Iexternal/mlib -Iexternal/vita-headers/include \
    tests/host/codec_engine.c tests/host/guest_memory_host.c -pthread -o "$build_dir/codec_engine"
"$build_dir/codec_engine"
