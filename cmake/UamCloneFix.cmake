# Rebuild the SDK UAM IR and interval objects in the build tree. The installed SDK and
# its archive remain unchanged; the source headers are from that same SDK.
function(vita2hos_fix_uam_clone nx_root)
    if(CMAKE_CONFIGURATION_TYPES)
        message(FATAL_ERROR "The Switch UAM archive patch requires a single-config generator such as Ninja")
    endif()
    set(imported "${nx_root}/include/uam/mesa-imported")
    set(original "${imported}/codegen/nv50_ir.cpp")
    set(archive "${nx_root}/lib/libuam.a")
    set(member "mesa-imported_codegen_nv50_ir.cpp.o")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}" "${archive}")
    file(READ "${original}" source)
    string(REPLACE "\r\n" "\n" source "${source}")
    set(before [==[
   for (int s = 0; srcExists(s); ++s) {
      i->setSrc(s, pol.get(getSrc(s)));
      i->src(s).mod = src(s).mod;
   }
]==])
    set(after [==[
   for (int s = 0; srcExists(s); ++s) {
      i->setSrc(s, pol.get(getSrc(s)));
      i->src(s).mod = src(s).mod;
      i->src(s).indirect[0] = src(s).indirect[0];
      i->src(s).indirect[1] = src(s).indirect[1];
      i->src(s).usedAsPtr = src(s).usedAsPtr;
   }
]==])
    string(FIND "${source}" "${before}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "UAM clone source changed; review SDK update before applying the metadata fix")
    endif()
    string(REPLACE "${before}" "${after}" patched "${source}")
    execute_process(COMMAND "${CMAKE_AR}" t "${archive}"
        OUTPUT_VARIABLE members RESULT_VARIABLE result OUTPUT_STRIP_TRAILING_WHITESPACE)
    string(REPLACE "\n" ";" members "${members}")
    set(archive_members "${members}")
    set(all_members "${members}")
    list(FILTER members INCLUDE REGEX "^mesa-imported_codegen_nv50_ir[.]cpp[.]o$")
    list(LENGTH members count)
    if(NOT result EQUAL 0 OR NOT count EQUAL 1)
        message(FATAL_ERROR "UAM archive layout changed; expected exactly one ${member}")
    endif()
    set(util_member "mesa-imported_codegen_nv50_ir_util.cpp.o")
    list(FILTER all_members INCLUDE REGEX "^mesa-imported_codegen_nv50_ir_util[.]cpp[.]o$")
    list(LENGTH all_members util_count)
    if(NOT util_count EQUAL 1)
        message(FATAL_ERROR "UAM archive layout changed; expected exactly one ${util_member}")
    endif()
    set(interface_member)
    set(interface_objects)
    set(interface_dependencies)
    if(TARGET vita_uam_interface)
        set(interface_member "source_compiler_iface.cpp.o")
        set(interface_members "${archive_members}")
        list(FILTER interface_members INCLUDE REGEX "^source_compiler_iface[.]cpp[.]o$")
        list(LENGTH interface_members interface_count)
        if(NOT interface_count EQUAL 1)
            message(FATAL_ERROR "UAM archive layout changed; expected exactly one ${interface_member}")
        endif()
        set(interface_objects $<TARGET_OBJECTS:vita_uam_interface>)
        set(interface_dependencies vita_uam_interface)
    endif()
    set(directory "${CMAKE_CURRENT_BINARY_DIR}/vita2hos-patched/uam")
    file(MAKE_DIRECTORY "${directory}")
    set(output "${directory}/nv50_ir.cpp")
    # Avoid recompiling the object on unchanged configure runs.
    if(EXISTS "${output}")
        file(READ "${output}" previous)
    endif()
    if(NOT "${previous}" STREQUAL "${patched}")
        file(WRITE "${output}" "${patched}")
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(util_original "${imported}/codegen/nv50_ir_util.cpp")
    set(util_output "${directory}/nv50_ir_util.cpp")
    set(util_patch "${CMAKE_SOURCE_DIR}/tools/prepare-uam-intervals.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${util_original}"
        "${imported}/codegen/nv50_ir_util.h" "${util_patch}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${util_patch}"
        --source "${util_original}" --output "${util_output}"
        RESULT_VARIABLE util_result ERROR_VARIABLE util_error)
    if(NOT util_result EQUAL 0)
        message(FATAL_ERROR "UAM interval preparation failed: ${util_error}")
    endif()
    set(store_original "${imported}/codegen/nv50_ir_peephole.cpp")
    set(store_output "${directory}/nv50_ir_peephole.cpp")
    set(store_patch "${CMAKE_SOURCE_DIR}/tools/prepare-uam-optimizer.py")
    set(store_member "mesa-imported_codegen_nv50_ir_peephole.cpp.o")
    set(store_members "${archive_members}")
    list(FILTER store_members INCLUDE REGEX "^mesa-imported_codegen_nv50_ir_peephole[.]cpp[.]o$")
    list(LENGTH store_members store_count)
    if(NOT store_count EQUAL 1)
        message(FATAL_ERROR "UAM archive layout changed; expected exactly one ${store_member}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${store_original}" "${store_patch}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${store_patch}"
        --source "${store_original}" --output "${store_output}"
        RESULT_VARIABLE store_result ERROR_VARIABLE store_error)
    if(NOT store_result EQUAL 0)
        message(FATAL_ERROR "UAM optimizer preparation failed: ${store_error}")
    endif()
    set(coordinates_original "${imported}/state_tracker/st_glsl_to_tgsi.cpp")
    set(coordinates_output "${directory}/st_glsl_to_tgsi.cpp")
    set(coordinates_patch "${CMAKE_SOURCE_DIR}/tools/prepare-uam-native-coordinates.py")
    set(coordinates_member "mesa-imported_state_tracker_st_glsl_to_tgsi.cpp.o")
    set(coordinates_members "${archive_members}")
    list(FILTER coordinates_members INCLUDE REGEX "^mesa-imported_state_tracker_st_glsl_to_tgsi[.]cpp[.]o$")
    list(LENGTH coordinates_members coordinates_count)
    if(NOT coordinates_count EQUAL 1)
        message(FATAL_ERROR "UAM archive layout changed; expected exactly one ${coordinates_member}")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${coordinates_original}" "${coordinates_patch}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${coordinates_patch}"
        --source "${coordinates_original}" --output "${coordinates_output}"
        RESULT_VARIABLE coordinates_result ERROR_VARIABLE coordinates_error)
    if(NOT coordinates_result EQUAL 0)
        message(FATAL_ERROR "UAM native-coordinate preparation failed: ${coordinates_error}")
    endif()
    set(operations_generator "${imported}/glsl/ir_expression_operation.py")
    set(operations_header "${directory}/ir_expression_operation.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${operations_generator}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${operations_generator}" enum
        OUTPUT_VARIABLE operations_text RESULT_VARIABLE operations_result ERROR_VARIABLE operations_error)
    if(NOT operations_result EQUAL 0)
        message(FATAL_ERROR "UAM expression header generation failed: ${operations_error}")
    endif()
    set(previous_operations "")
    if(EXISTS "${operations_header}")
        file(READ "${operations_header}" previous_operations)
    endif()
    if(NOT "${previous_operations}" STREQUAL "${operations_text}")
        file(WRITE "${operations_header}" "${operations_text}")
    endif()
    add_library(vita_uam_codegen OBJECT "${output}" "${util_output}" "${store_output}" "${coordinates_output}")
    target_include_directories(vita_uam_codegen PRIVATE "${directory}" "${imported}" "${imported}/state_tracker")
    # The SDK UAM is built without its unavailable debug-only compiler support.
    target_compile_definitions(vita_uam_codegen PRIVATE NDEBUG HAVE_POSIX_MEMALIGN _POSIX_C_SOURCE=200112L)
    set(fixed_archive "${directory}/libuam.a")
    add_custom_command(OUTPUT "${fixed_archive}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${archive}" "${fixed_archive}"
        COMMAND "${CMAKE_AR}" d "${fixed_archive}" "${member}" "${util_member}" "${store_member}" "${coordinates_member}" ${interface_member}
        COMMAND "${CMAKE_AR}" rcs "${fixed_archive}" $<TARGET_OBJECTS:vita_uam_codegen> ${interface_objects}
        DEPENDS vita_uam_codegen $<TARGET_OBJECTS:vita_uam_codegen> ${interface_dependencies} ${interface_objects} "${archive}"
        COMMAND_EXPAND_LISTS VERBATIM)
    add_custom_target(vita_uam_archive DEPENDS "${fixed_archive}")
    add_library(vita_uam STATIC IMPORTED)
    set_target_properties(vita_uam PROPERTIES IMPORTED_LOCATION "${fixed_archive}")
    add_dependencies(vita_uam vita_uam_archive)
    # Reuse cache entries across unrelated runtime changes, but invalidate them
    # whenever the SDK/backend patches, compiler options or wrapper change.
    get_directory_property(directory_options COMPILE_OPTIONS)
    get_target_property(codegen_options vita_uam_codegen COMPILE_OPTIONS)
    get_target_property(codegen_definitions vita_uam_codegen COMPILE_DEFINITIONS)
    set(cache_signature "opt3-cache1:${CMAKE_CXX_COMPILER_ID}:${CMAKE_CXX_COMPILER_VERSION}:${CMAKE_BUILD_TYPE}:${CMAKE_CXX_FLAGS}:${CMAKE_CXX_FLAGS_RELEASE}:${CMAKE_CXX_FLAGS_DEBUG}:${directory_options}:${codegen_options}:${codegen_definitions}")
    if(TARGET vita_uam_interface)
        get_target_property(interface_options vita_uam_interface COMPILE_OPTIONS)
        get_target_property(interface_definitions vita_uam_interface COMPILE_DEFINITIONS)
        string(APPEND cache_signature ":${interface_options}:${interface_definitions}")
    endif()
    set(deko_library "${nx_root}/lib/libdeko3d.a")
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(deko_library "${nx_root}/lib/libdeko3dd.a")
    endif()
    foreach(input "${archive}" "${original}" "${util_original}" "${util_patch}" "${store_original}" "${store_patch}"
            "${coordinates_original}" "${coordinates_patch}"
            "${operations_generator}" "${operations_header}"
            "${CMAKE_SOURCE_DIR}/cmake/UamCloneFix.cmake"
            "${CMAKE_SOURCE_DIR}/source/uam_compiler_iface_c.cpp"
            "${CMAKE_SOURCE_DIR}/source/uam_memory_writer.cpp"
            "${CMAKE_SOURCE_DIR}/include/uam_memory_writer.h"
            "${CMAKE_SOURCE_DIR}/include/uam_output_layout.h"
            "${CMAKE_SOURCE_DIR}/cmake/UamMemoryWriter.cmake"
            "${CMAKE_SOURCE_DIR}/tools/prepare-uam-memory-header.py"
            "${nx_root}/include/uam/compiler_iface.h"
            "${nx_root}/include/uam/compiler_iface.cpp"
            "${nx_root}/include/uam/dksh.h"
            "${nx_root}/include/uam/nv_shader_header.h"
            "${CMAKE_SOURCE_DIR}/source/uam_shader_cache.c"
            "${CMAKE_SOURCE_DIR}/include/cache_file_rename.h"
            "${CMAKE_SOURCE_DIR}/include/cache_file_layout.h"
            "${CMAKE_SOURCE_DIR}/include/cache_store_timing.h"
            "${CMAKE_SOURCE_DIR}/include/cache_directory_scan.h"
            "${CMAKE_SOURCE_DIR}/include/uam_dksh.h" "${deko_library}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
        file(SHA256 "${input}" input_hash)
        string(APPEND cache_signature ":${input_hash}")
    endforeach()
    string(SHA256 cache_revision "${cache_signature}")
    set(VITA2HOS_UAM_CACHE_REVISION "${cache_revision}" PARENT_SCOPE)
endfunction()
