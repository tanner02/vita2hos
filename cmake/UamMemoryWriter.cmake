function(vita2hos_uam_memory_writer target nx_root)
    set(original "${nx_root}/include/uam/compiler_iface.h")
    set(preparer "${CMAKE_SOURCE_DIR}/tools/prepare-uam-memory-header.py")
    set(directory "${CMAKE_CURRENT_BINARY_DIR}/vita2hos-patched/uam-memory-include")
    set(output "${directory}/uam/compiler_iface.h")
    set(implementation "${nx_root}/include/uam/compiler_iface.cpp")
    set(copy "${directory}/uam/compiler_iface.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${original}" "${implementation}" "${preparer}")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${preparer}" --source "${original}" --output "${output}"
        RESULT_VARIABLE result ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "UAM memory header preparation failed: ${error}")
    endif()
    target_include_directories(${target} BEFORE PRIVATE "${directory}" "${nx_root}/include/uam")
    target_sources(${target} PRIVATE "${CMAKE_SOURCE_DIR}/source/uam_memory_writer.cpp")
    # Recompile the interface with the same class declaration as its callers;
    # a layout-neutral friend still changes the C++ ODR token sequence.
    configure_file("${implementation}" "${copy}" COPYONLY)
    add_library(vita_uam_interface OBJECT "${copy}")
    target_include_directories(vita_uam_interface PRIVATE "${directory}"
        "${nx_root}/include/uam" "${nx_root}/include/uam/mesa-imported")
    target_compile_definitions(vita_uam_interface PRIVATE NDEBUG HAVE_POSIX_MEMALIGN _POSIX_C_SOURCE=200112L)
endfunction()
