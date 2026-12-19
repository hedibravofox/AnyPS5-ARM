if(APPLE)
    add_test_executable(agc_metal_triangle_tests EXCLUDE_FROM_ALL
            tests/MetalTriangle.cpp
            ${agcTriangleHeaders}
    )

    target_include_directories(agc_metal_triangle_tests PRIVATE
            ${LIBS_INCLUDE_DIR}
            ${agcTestShaderGeneratedRoot}
            ${CMAKE_SOURCE_DIR}/core/shader/recompiler
            ${ANYPS5_VULKAN_HEADERS_INCLUDE_DIR}
    )

    target_link_libraries(agc_metal_triangle_tests PRIVATE
            libSceAgcDriver
            SDL2-static
            libc
    )

    set_target_properties(agc_metal_triangle_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(BUILD_TESTING)
        agc_add_default_test(agc_metal_triangle_tests)
    endif()
endif()
