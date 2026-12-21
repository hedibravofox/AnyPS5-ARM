if(APPLE)
    add_test_executable(agc_metal_shader_cache_tests EXCLUDE_FROM_ALL
            tests/MetalShaderCache.cpp
    )

    target_include_directories(agc_metal_shader_cache_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
            ${CMAKE_SOURCE_DIR}/core/shader/recompiler
            ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
    )

    target_link_libraries(agc_metal_shader_cache_tests PRIVATE
            libSceAgcDriver
            libc
    )

    set_target_properties(agc_metal_shader_cache_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_shader_cache_tests)
    endif()
endif()
