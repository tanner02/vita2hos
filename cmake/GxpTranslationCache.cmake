function(vita2hos_gxp_translation_cache target nx_root)
    # Hash the actual compiled translator dependencies, including build patches,
    # rather than relying on the enclosing runtime commit or guest pointers.
    set(archives
        "${nx_root}/lib/libspirv-cross-core.a"
        "${nx_root}/lib/libspirv-cross-glsl.a"
        "${nx_root}/lib/libfmt.a")
    set(inputs
        "${CMAKE_SOURCE_DIR}/source/vita3k_shader_recompiler_iface_c.cpp"
        "${CMAKE_SOURCE_DIR}/include/vita3k_shader_recompiler_iface_c.h"
        "${CMAKE_SOURCE_DIR}/source/modules/SceGxm.c"
        "${CMAKE_SOURCE_DIR}/source/gxm_shader_identity.c"
        "${CMAKE_SOURCE_DIR}/include/gxm/shader_identity.h"
        "${CMAKE_SOURCE_DIR}/source/gxm_compiled_cache.c"
        "${CMAKE_SOURCE_DIR}/source/uam_shader_cache.c"
        "${CMAKE_SOURCE_DIR}/include/cache_file_rename.h"
        "${CMAKE_SOURCE_DIR}/include/cache_file_layout.h"
        "${CMAKE_SOURCE_DIR}/include/cache_store_timing.h"
        "${CMAKE_SOURCE_DIR}/include/cache_directory_scan.h"
        "${CMAKE_SOURCE_DIR}/include/uam_dksh.h"
        "${CMAKE_SOURCE_DIR}/cmake/GxpTranslationCache.cmake"
        "${CMAKE_SOURCE_DIR}/cmake/WriteGxpCacheRevision.cmake")
    set(list_file "${CMAKE_CURRENT_BINARY_DIR}/gxp-cache-inputs.cmake")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/gxp_translation_revision.c")
    set(content "set(backend \"${VITA2HOS_UAM_CACHE_REVISION}\")\nset(inputs\n")
    foreach(dependency shader gxm SPIRV glslang)
        string(APPEND content "    \"$<TARGET_FILE:${dependency}>\"\n")
    endforeach()
    foreach(input IN LISTS archives inputs)
        string(APPEND content "    \"${input}\"\n")
    endforeach()
    string(APPEND content ")\n")
    file(GENERATE OUTPUT "${list_file}" CONTENT "${content}")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" "-DINPUT_LIST=${list_file}" "-DOUTPUT=${output}"
            -P "${CMAKE_SOURCE_DIR}/cmake/WriteGxpCacheRevision.cmake"
        DEPENDS shader gxm SPIRV glslang ${archives} ${inputs} "${list_file}"
        VERBATIM)
    target_sources(${target} PRIVATE "${output}")
endfunction()
