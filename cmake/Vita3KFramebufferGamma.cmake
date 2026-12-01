# Append a gamma flag to the shared fragment-info block and decode raw sRGB
# previous-color reads in the GLSL texture-barrier path. Keep Vita3K pristine.
function(vita2hos_framebuffer_gamma_replace_once output source before after label)
    string(FIND "${source}" "${before}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "Vita3K framebuffer gamma ${label} anchor is missing")
    endif()
    string(LENGTH "${before}" before_length)
    math(EXPR tail_start "${found} + ${before_length}")
    string(SUBSTRING "${source}" ${tail_start} -1 tail)
    string(FIND "${tail}" "${before}" duplicate)
    if(NOT duplicate EQUAL -1)
        message(FATAL_ERROR "Vita3K framebuffer gamma ${label} anchor is duplicated")
    endif()
    string(REPLACE "${before}" "${after}" patched "${source}")
    set(${output} "${patched}" PARENT_SCOPE)
endfunction()

function(vita2hos_add_framebuffer_gamma repo)
    set(header "${repo}/external/Vita3K/vita3k/shader/include/shader/uniform_block.h")
    set(translator_original "${repo}/external/Vita3K/vita3k/shader/src/spirv_recompiler.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${header}" "${translator_original}")

    file(READ "${header}" header_source)
    string(REPLACE "\r\n" "\n" header_source "${header_source}")
    vita2hos_framebuffer_gamma_replace_once(header_patched "${header_source}"
        [=[    float res_multiplier;]=]
        [=[    float res_multiplier;
    float color_surface_gamma = 0.0f;]=]
        "uniform member")
    vita2hos_framebuffer_gamma_replace_once(header_patched "${header_patched}"
        [=[    FRAG_UNIFORM_res_multiplier
};]=]
        [=[    FRAG_UNIFORM_res_multiplier,
    FRAG_UNIFORM_color_surface_gamma
};]=]
        "uniform enum")

    set(overlay_root "${CMAKE_CURRENT_BINARY_DIR}/vita2hos-patched/framebuffer-gamma/include")
    set(overlay_header "${overlay_root}/shader/uniform_block.h")
    file(MAKE_DIRECTORY "${overlay_root}/shader")
    set(previous_header "")
    if(EXISTS "${overlay_header}")
        file(READ "${overlay_header}" previous_header)
    endif()
    if(NOT "${previous_header}" STREQUAL "${header_patched}")
        file(WRITE "${overlay_header}" "${header_patched}")
    endif()
    target_include_directories(shader BEFORE PUBLIC "${overlay_root}")

    get_target_property(shader_sources shader SOURCES)
    set(translator_index -1)
    set(translator_input "")
    set(source_index 0)
    foreach(path IN LISTS shader_sources)
        get_filename_component(basename "${path}" NAME)
        if(basename STREQUAL "spirv_recompiler.cpp")
            if(NOT translator_index EQUAL -1)
                message(FATAL_ERROR "Vita3K framebuffer gamma expected one translator source")
            endif()
            set(translator_index ${source_index})
            set(translator_input "${path}")
        endif()
        math(EXPR source_index "${source_index} + 1")
    endforeach()
    if(translator_index EQUAL -1)
        message(FATAL_ERROR "Vita3K framebuffer gamma translator source is missing")
    endif()
    if(NOT IS_ABSOLUTE "${translator_input}")
        set(translator_input "${repo}/external/Vita3K/vita3k/shader/${translator_input}")
    endif()
    if(NOT EXISTS "${translator_input}")
        message(FATAL_ERROR "Vita3K framebuffer gamma translator source does not exist: ${translator_input}")
    endif()

    file(READ "${translator_input}" translator_source)
    string(REPLACE "\r\n" "\n" translator_source "${translator_source}")
    vita2hos_framebuffer_gamma_replace_once(translator_patched "${translator_source}"
        [=[std::vector<spv::Id> uniform_composition = { f32, f32, f32, f32, f32 };]=]
        [=[std::vector<spv::Id> uniform_composition = { f32, f32, f32, f32, f32, f32 };]=]
        "uniform composition")
    vita2hos_framebuffer_gamma_replace_once(translator_patched "${translator_patched}"
        [=[        ADD_FRAG_UNIFORM_MEMBER(res_multiplier);]=]
        [=[        ADD_FRAG_UNIFORM_MEMBER(res_multiplier);
        ADD_FRAG_UNIFORM_MEMBER(color_surface_gamma);]=]
        "uniform member decoration")

    set(read_anchor [=[                source = b.createOp(spv::OpImageRead, v4, { b.createLoad(color_attachment, spv::NoPrecision), current_coord });

                if (translation_state.is_vulkan) {]=])
    set(read_replacement [=[                source = b.createOp(spv::OpImageRead, v4, { b.createLoad(color_attachment, spv::NoPrecision), current_coord });

                if (translation_state.is_target_glsl && !translation_state.is_vulkan && features.support_texture_barrier) {
                    const spv::Id f32 = b.makeFloatType(32);
                    const spv::Id v3 = b.makeVectorType(f32, 3);
                    const spv::Id b3 = b.makeVectorType(b.makeBoolType(), 3);
                    const spv::Id gamma_field = utils::create_access_chain(b, spv::StorageClassUniform,
                        translation_state.render_info_id, { b.makeIntConstant(FRAG_UNIFORM_color_surface_gamma) });
                    const spv::Id gamma_enabled = b.createBinOp(spv::OpFOrdGreaterThan, b.makeBoolType(),
                        b.createLoad(gamma_field, spv::NoPrecision), b.makeFloatConstant(0.5f));
                    const spv::Id old_source = source;
                    spv::Builder::If gamma_branch(gamma_enabled, spv::SelectionControlMaskNone, b);
                    const spv::Id original_rgb = b.createOp(spv::OpVectorShuffle, v3,
                        { { true, source }, { true, source }, { false, 0 }, { false, 1 }, { false, 2 } });
                    const spv::Id below_cutoff = b.createBinOp(spv::OpFOrdLessThanEqual, b3, original_rgb,
                        utils::make_uniform_vector_from_type(b, v3, 0.04045f));
                    const spv::Id linear_segment = b.createBinOp(spv::OpFDiv, v3, original_rgb,
                        utils::make_uniform_vector_from_type(b, v3, 12.92f));
                    const spv::Id shifted = b.createBinOp(spv::OpFAdd, v3, original_rgb,
                        utils::make_uniform_vector_from_type(b, v3, 0.055f));
                    const spv::Id scaled = b.createBinOp(spv::OpFDiv, v3, shifted,
                        utils::make_uniform_vector_from_type(b, v3, 1.055f));
                    const spv::Id nonlinear_segment = b.createBuiltinCall(v3, utils.std_builtins,
                        GLSLstd450Pow, { scaled, utils::make_uniform_vector_from_type(b, v3, 2.4f) });
                    const spv::Id decoded_rgb = b.createTriOp(spv::OpSelect, v3, below_cutoff,
                        linear_segment, nonlinear_segment);
                    source = b.createOp(spv::OpVectorShuffle, b.makeVectorType(f32, 4),
                        { { true, decoded_rgb }, { true, source }, { false, 0 }, { false, 1 },
                          { false, 2 }, { false, 6 } });
                    store_source_result();
                    gamma_branch.makeBeginElse();
                    source = old_source;
                    store_source_result();
                    gamma_branch.makeEndIf();
                    source = spv::NoResult;
                } else if (translation_state.is_vulkan) {]=])
    vita2hos_framebuffer_gamma_replace_once(translator_patched "${translator_patched}"
        "${read_anchor}" "${read_replacement}" "floating image-read decode insertion")

    set(translator_output "${CMAKE_CURRENT_BINARY_DIR}/vita2hos-patched/framebuffer-gamma/spirv_recompiler.cpp")
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/vita2hos-patched/framebuffer-gamma")
    set(previous_translator "")
    if(EXISTS "${translator_output}")
        file(READ "${translator_output}" previous_translator)
    endif()
    if(NOT "${previous_translator}" STREQUAL "${translator_patched}")
        file(WRITE "${translator_output}" "${translator_patched}")
    endif()
    list(REMOVE_AT shader_sources ${translator_index})
    list(APPEND shader_sources "${translator_output}")
    set_property(TARGET shader PROPERTY SOURCES "${shader_sources}")
endfunction()
