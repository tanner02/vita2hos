# Reserve native locations for packed C10 bytes and non-register array elements.
# Compose with the generated uniform-shuffle source; never edit Vita3K.
function(vita2hos_vertex_replace_once output source before after label)
    string(FIND "${source}" "${before}" first)
    if(first EQUAL -1)
        message(FATAL_ERROR "Vita3K ${label} changed; review packed input patch")
    endif()
    string(LENGTH "${before}" length)
    math(EXPR tail_start "${first} + ${length}")
    string(SUBSTRING "${source}" ${tail_start} -1 tail)
    string(FIND "${tail}" "${before}" duplicate)
    if(NOT duplicate EQUAL -1)
        message(FATAL_ERROR "Vita3K ${label} is not unique; review packed input patch")
    endif()
    string(REPLACE "${before}" "${after}" result "${source}")
    set(${output} "${result}" PARENT_SCOPE)
endfunction()

function(vita2hos_fix_vertex_locations repo)
    target_include_directories(shader PRIVATE "${repo}/include")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${repo}/include/gxm/packed_input.h")
    get_target_property(sources shader SOURCES)
    foreach(name spirv_recompiler usse_program_analyzer)
        set(index -1)
        set(i 0)
        foreach(path IN LISTS sources)
            get_filename_component(basename "${path}" NAME)
            if(basename STREQUAL "${name}.cpp")
                if(NOT index EQUAL -1)
                    message(FATAL_ERROR "Duplicate Vita3K ${name} source; review vertex location patch")
                endif()
                set(index ${i})
                set(input "${path}")
            endif()
            math(EXPR i "${i} + 1")
        endforeach()
        if(index EQUAL -1)
            message(FATAL_ERROR "Vita3K ${name} source missing; review vertex location patch")
        endif()
        if(NOT IS_ABSOLUTE "${input}")
            set(input "${repo}/external/Vita3K/vita3k/shader/${input}")
        endif()
        # The generated shuffle copy is recreated by its configure function.
        # Only track original dependency files to avoid a regeneration loop.
        if(name STREQUAL "usse_program_analyzer")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
        endif()
        file(READ "${input}" source)
        string(REPLACE "\r\n" "\n" source "${source}")
        if(name STREQUAL "spirv_recompiler")
            set(before "                           in_fcount_allocated += ((input.array_size * input.component_count + 3) / 4 * 4);")
            set(after [==[
                           const uint64_t logical_components = uint64_t(input.array_size) * input.component_count;
                           const uint64_t location_components = s.regformat && input.type == DataType::C10 ?
                               (logical_components * 10 + 7) / 8 : logical_components;
                           in_fcount_allocated += s.regformat ? ((location_components + 3) / 4 * 4) :
                               uint64_t(input.array_size) * 4;]==])
        else()
            set(before "            fcount_allocated += ((parameter.array_size * parameter.component_count + 3) / 4) * 4;")
            set(after [==[
            const uint64_t logical_components = uint64_t(parameter.array_size) * parameter.component_count;
            const uint64_t location_components = regformat && parameter.type == SCE_GXM_PARAMETER_TYPE_C10 ?
                (logical_components * 10 + 7) / 8 : logical_components;
            fcount_allocated += regformat ? ((location_components + 3) / 4) * 4 :
                uint64_t(parameter.array_size) * 4;]==])
        endif()
        string(FIND "${source}" "${before}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR "Vita3K ${name} vertex allocation changed; review dependency update")
        endif()
        string(LENGTH "${before}" statement_length)
        math(EXPR tail_start "${found} + ${statement_length}")
        string(SUBSTRING "${source}" ${tail_start} -1 tail)
        string(FIND "${tail}" "${before}" duplicate)
        if(NOT duplicate EQUAL -1)
            message(FATAL_ERROR "Vita3K ${name} allocation statement is not unique; review dependency update")
        endif()
        string(REPLACE "${before}" "${after}" patched "${source}")
        if(name STREQUAL "spirv_recompiler")
            # Packed register inputs use artificial uvec4 arrays, unlike typed
            # matrix columns and uniforms. Track that distinction explicitly.
            vita2hos_vertex_replace_once(patched "${patched}"
                "    bool pa; // otherwise sa"
                "    bool pa; // otherwise sa\n    bool packed_input = false;"
                "VarToReg flags")
            vita2hos_vertex_replace_once(patched "${patched}"
                "DataType dtype = DataType::F32) {"
                "DataType dtype = DataType::F32, bool packed_input = false) {"
                "input initialization signature")
            vita2hos_vertex_replace_once(patched "${patched}"
                "            var_to_reg.dtype = unsigned_matching_type;"
                "            var_to_reg.dtype = unsigned_matching_type;\n            var_to_reg.packed_input = true;"
                "register input classification")
            vita2hos_vertex_replace_once(patched "${patched}"
                "var_to_reg.size, var_to_reg.var, var_to_reg.dtype);"
                "var_to_reg.size, var_to_reg.var, var_to_reg.dtype, var_to_reg.packed_input);"
                "input initialization call")
            set(before "            utils::store(b, parameters, utils, features, dest, b.createLoad(elm, spv::NoPrecision), dest_mask, 0 + i * 4);")
            set(after [==[
            GxmPackedInputChunk chunk{static_cast<uint32_t>(i * 4), dest_mask};
            if (packed_input && !gxm_packed_input_chunk(size,
                    static_cast<uint32_t>(get_data_type_size(dtype)), static_cast<uint32_t>(i), &chunk))
                throw std::runtime_error("Invalid packed input chunk");
            utils::store(b, parameters, utils, features, dest, b.createLoad(elm, spv::NoPrecision),
                static_cast<uint8_t>(chunk.component_mask), static_cast<int>(chunk.register_offset));]==])
            vita2hos_vertex_replace_once(patched "${patched}" "${before}" "${after}"
                "array input register writes")
            set(patched "#include <stdexcept>\n#include \"gxm/packed_input.h\"\n${patched}")
        endif()
        set(output "${CMAKE_CURRENT_BINARY_DIR}/vita2hos-patched/vertex-locations/${name}.cpp")
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/vita2hos-patched/vertex-locations")
        set(previous "")
        if(EXISTS "${output}")
            file(READ "${output}" previous)
        endif()
        if(NOT "${previous}" STREQUAL "${patched}")
            file(WRITE "${output}" "${patched}")
        endif()
        list(REMOVE_AT sources ${index})
        list(APPEND sources "${output}")
    endforeach()
    set_property(TARGET shader PROPERTY SOURCES "${sources}")
endfunction()
