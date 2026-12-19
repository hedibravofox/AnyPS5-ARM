if(APPLE)
    add_test_executable(agc_metal_tessellation_buffer_sizes_tests EXCLUDE_FROM_ALL
            tests/MetalTessellationBufferSizes.mm
            ${agcBufferSizesHeaders}
    )

    target_include_directories(agc_metal_tessellation_buffer_sizes_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
            ${agcTestShaderGeneratedRoot}
            ${CMAKE_SOURCE_DIR}/core/shader/recompiler
            ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
    )

    target_link_libraries(agc_metal_tessellation_buffer_sizes_tests PRIVATE
            libSceAgcDriver
            SDL2-static
            libc
            "-framework Metal"
            "-framework Foundation"
    )

    set_source_files_properties(tests/MetalTessellationBufferSizes.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    set_target_properties(agc_metal_tessellation_buffer_sizes_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_tessellation_buffer_sizes_tests)
    endif()
endif()
