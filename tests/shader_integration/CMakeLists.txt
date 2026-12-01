cmake_minimum_required(VERSION 3.20)
project(vita2hos_shader_integration LANGUAGES C CXX)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(REPO "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
find_package(fmt REQUIRED)
set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
set(ENABLE_GLSLANG_BINARIES OFF CACHE BOOL "" FORCE)
set(ENABLE_SPVREMAPPER OFF CACHE BOOL "" FORCE)
set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${REPO}/external/Vita3K/external/glslang" glslang)
set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${REPO}/external/Vita3K/external/SPIRV-Cross" spirv-cross)
add_library(util INTERFACE)
target_include_directories(util INTERFACE stubs "${REPO}/include/vita3k"
    "${REPO}/external/Vita3K/vita3k/util/include" "${REPO}/external/vita-headers/include")
target_link_libraries(util INTERFACE fmt::fmt)
add_library(features INTERFACE)
target_include_directories(features INTERFACE "${REPO}/external/Vita3K/vita3k/features/include")
add_subdirectory("${REPO}/external/Vita3K/vita3k/gxm" gxm)
add_subdirectory("${REPO}/external/Vita3K/vita3k/shader" shader)
include("${REPO}/cmake/Vita3KUniformShuffle.cmake")
vita2hos_fix_uniform_shuffle("${REPO}")
include("${REPO}/cmake/Vita3KVertexLocations.cmake")
vita2hos_fix_vertex_locations("${REPO}")
include("${REPO}/cmake/Vita3KFramebufferGamma.cmake")
vita2hos_add_framebuffer_gamma("${REPO}")
add_executable(shader_integration main.cpp
    "${REPO}/source/vita3k_shader_recompiler_iface_c.cpp" "${REPO}/source/gxm_uniform_layout.c"
    "${REPO}/source/gxm_texture_usage.c")
target_include_directories(shader_integration PRIVATE "${REPO}/include"
    "${REPO}/external/Vita3K/external/glslang")
target_link_libraries(shader_integration PRIVATE shader spirv-cross-glsl)
enable_testing()
foreach(mode debug release)
    add_executable(vita3k_logging_${mode} logging.cpp)
    target_include_directories(vita3k_logging_${mode} PRIVATE "${REPO}/tests/host/stubs")
    target_link_libraries(vita3k_logging_${mode} PRIVATE gxm util)
    if(mode STREQUAL "release")
        target_compile_definitions(vita3k_logging_${mode} PRIVATE NDEBUG)
    else()
        target_compile_options(vita3k_logging_${mode} PRIVATE
            "$<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>")
    endif()
    add_test(NAME shader_logging_${mode} COMMAND vita3k_logging_${mode})
endforeach()
add_dependencies(shader_integration vita3k_logging_debug vita3k_logging_release)
add_test(NAME real_gxp_layouts COMMAND shader_integration
    "${REPO}/external/Vita3K/tools/native-tool/src/shaders")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME captured_input_hints COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/test_capture_hints.py" "$<TARGET_FILE:shader_integration>"
    "${REPO}/external/Vita3K/tools/native-tool/src/shaders/texture_v.gxp")
add_test(NAME framebuffer_read_translation COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/test_framebuffer_read.py" "$<TARGET_FILE:shader_integration>"
    "${REPO}/external/Vita3K/tools/native-tool/src/shaders/clear_f.gxp")
add_test(NAME framebuffer_gamma_translation COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/test_framebuffer_gamma.py" "$<TARGET_FILE:shader_integration>"
    "${REPO}/external/Vita3K/tools/native-tool/src/shaders/clear_f.gxp")
